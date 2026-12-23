# Changelog

Newest first. Each section is also the text of that version's GitHub release, which adds a line on how it was tested.

## 0.10.0

**Report a problem from inside the app.**

- **Save a report** makes one file about a game that stopped or looks wrong: the logs, the versions of the app and the graphics driver, the device and, while the game runs, a picture. You see everything in it first. It stays on your device until you share it or save it.
- A game's page says when the game stopped by itself, and why: a crash, no memory left, or an error.
- In the game, open the menu (L3 + R3, or swipe from the left edge) and choose **Report a problem**. The game waits while you look at the report.
- Your player name, typed text, the names of your controllers, folders outside the app and addresses are taken out of the logs. The picture can be left out.
- The last lines before the game stops itself are no longer lost, and the checks in Settings no longer replace the game's log.

## 0.9.0

**Keep your saves when you uninstall the app.**

- **Save a copy** on a game's page writes all of its saves to one file, where you choose. Uninstalling Macadamia deletes the saves inside it, but not that file.
- **Restore** puts them back, also after installing the app again: add the game, open its page and pick the file. It replaces the saves the game has then, after asking you.
- A damaged file, a file of another game or a full device does not touch the saves you have. A restore that is cut off is finished, or undone, before the game starts.
- The page shows when the game last saved. Close the game before you copy or restore its saves.

## 0.8.0

**The on-screen buttons leave the picture free when you play with real ones.**

- The touch buttons hide as soon as you press a button or a trigger or move a stick, and stay hidden, also during a film. Before, they came back after 30 seconds. A stick that is a little off centre does not count.
- Touch the screen to bring them back. That first touch presses nothing. They also come back when the controller disconnects.
- A touch button that you still hold when they hide is let go in the game at once.
- **Settings > Touch controls**: automatic, always or never. The quick menu in the game (swipe from the left edge, or L3 + R3) has the same choice, and opens with "never" too.

## 0.7.0

- The library now shows artwork for the selected game above a row of covers. Tap a cover to preview it and again to open it, or use the D-pad and A.
- Choose **Mint** (the default) or **Amber** under **Settings → Interface color**. Macadamia remembers your choice.
- New Macadamia wordmark and launcher icon, including a monochrome icon for themed launchers.

## 0.6.1

**Cleaner files, for when the project is public.** Nothing changes in how games run.

- The app no longer contains folder names of the computer that built it. A release is refused if one comes back.
- Licences in Settings: added the missing ones of SoftFloat, AMD FSR, SDL's colour conversion and some parts of shadPS4. The credits now name Mesa and ps4-pkg-tools.

## 0.5.1

- A little faster (1-2 % in front of the Shrine): the graphics chip now waits only where the game itself asks for it. Before, it waited whenever two jobs shared a block of memory. That halves the renderer's waits, from about 620 to 310 per frame. (PAT-120)
- The app uses [Macadamia Turnip 1.0.0](https://github.com/tenapato/macadamia-turnip), its graphics driver, which now has its own open-source repository. The driver itself has not changed.

**Known problem:** after "Quit Game", the title menu does not offer to continue your game. Choosing "New Game" there may overwrite your progress. Close the app and start it again instead: it loads your save by itself.

## 0.5.0

**Add games from inside the app, and a little more speed.**

- **Add game** on the library page: pick the PKG of your own dump, and the app checks it, shows what it is and unpacks it into its folder. You can leave the app while it works, or cancel. Shadow of the Colossus (13.6 GB) took 54 seconds on the AYN Thor. Store packages are encrypted and updates are not supported yet; both are refused with a message.
- **Remove** on a game's page deletes the unpacked game. Your saves and the PKG stay.
- About 5 % faster in front of the Shrine (16.1-16.3 FPS instead of 15.2-15.7). When the game needs a result from the graphics chip, it now waits for the work that made it, not for everything queued. 23.9 million bytes read this way were compared with the old way: no difference.

**Known problems**

- Still about 16 FPS in the heaviest place. `docs/PLAN.md` has what limits it and what we tried.
- In one of more than 80 test starts the game ran with a black picture. Starting it again helped; the cause is not known yet.

## 0.4.0

**A library, and games on your home screen.**

- The app opens on your games, with the cover, name and version from your own dump. The last played comes first, and a controller can move through all of it.
- Each game has a page: play it, change its options, or **add it to the home screen**. The icon starts the game, or returns to it when it is still running. Your launcher asks to confirm; Cocoon on the AYN Thor asks on the bottom screen.
- Games that Macadamia cannot run yet are shown, but cannot be started.
- The checks, the graphics driver and the credits are in Settings.

Speed is the same as in 0.3.0.

## 0.3.0

**Shadow of the Colossus runs.** The European version 1.00 starts, plays its intro and reaches gameplay in front of the Shrine on the AYN Thor. It is slow and unfinished: see below.

**New**

- The app finds your unpacked game in its folder, prepares it on the device and starts it.
- A graphics driver is in the app: Mesa's Turnip with a feature the game needs (fragment shader barycentrics). Upstream expected it to work only on newer chips; it works on the Thor's Adreno 740, and is faster than imitating the feature. It also fixed black ground in our tests.
- The recompiler translates all of this game's code: 59,721 functions with nothing missing, in about 5 minutes on the Thor. It learned masked vector loads and stores for that.

**What to expect on the Thor**

- About 16 FPS in front of the Shrine, the heaviest place we tested, at 960x540 scaled up; 18-19 with the sun shadows off (a button in the app). The first menus run at 30.
- **The game does not use our recompiled code yet.** It runs by translating the code while it plays (FEX). Connecting the two is the next step.
- Most game sound is missing (see 0.2.0).
- Not tested: a colossus fight, saving and loading beyond the first save, long sessions.

## 0.2.0

The first app. **No game runs yet:** it checks your device and shows that the parts work together.

**What it does**

- Translates two small test programs on the device with the built-in recompiler, runs them and compares every result with the original.
- Tests the second way to run PS4 code (translating while it runs) that will be the fallback.
- Tests Vulkan, then starts the renderer that games will use.
- Loads a graphics driver from a `.zip` file (Turnip).

**On the AYN Thor** (Adreno 740, Android 13) everything passes with the TurnipZ 0.5.0 driver. With the built-in driver, the game renderer does not start. No driver is included: add one in the app.

**New underneath:** the PS4 runtime, renderer and loader of [ShadowOfTheColossus-Android](https://github.com/AjncSystem/ShadowOfTheColossus-Android) by AjncSystem, which builds on [shadPS4](https://github.com/shadps4-emu/shadPS4), without its sound mixer, whose licence does not fit ours.

`macadamia-0.2.0.apk` is the app. The zip is the recompiler alone, for developers; it works as in 0.1.0.

## 0.1.0

The first release: the recompiler, running on an Android device. **For developers. There is no app yet, and no game runs.**

It translates x86-64 PS4-style programs to ARM64 on the device itself. Tested on an AYN Thor with Android 13, with our own small test programs only, never with game code.

**What it has**

- Builds that need nothing but the device: LLVM and the linker are inside the program.
- No ties to one game: module names, addresses and entry points come from the input.
- x86 memory ordering by default (`--tso=full`), for vector accesses too.
- Faster matrix math with that ordering on: 0.72 ms instead of 1.16 ms in our benchmark on the Thor.

**Wrong translations fixed since the original tool**

- Two fibers waiting at the same call got each other's saved registers.
- Floating-point operations could move across a change of the rounding mode.
- `crc32` with a 64-bit operand gave a wrong result.
- Another thread could see a vector (16-byte) write out of order with the writes around it.

**Known limits**

- The order of vector accesses is not kept across function calls. `--vector-order=all` does that, but made our vector matrix test 85 % slower.
- The sign of the NaN that 0/0 gives differs from a real x86 CPU.
- The results are compared with x86-64 code running under Rosetta, not on an Intel or AMD CPU.

Macadamia is a modified version of the [Bloodborne Android Rebuild Tool](https://github.com/ducvd89/Bloodborne-android-rebuild-tool) by ducvd89, not an official release of it.
