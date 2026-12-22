# Changelog

Newest first. Each section is also the text of that version's GitHub release.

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
