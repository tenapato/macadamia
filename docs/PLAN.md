# Macadamia: plan

2026-12-21. Merged from two independent drafts. Performance numbers are the upstream authors' own. Test device: AYN Thor Max (16 GB).

**Status (2026-12-22):** C0 is done. The Thor recompiles both synthetic programs itself, and the results match the original x86-64 code (`tests/recomp/run.py --device`), except the sign of the NaN that 0/0 gives, which is a known difference. The reference is Rosetta, not an Intel or AMD CPU. No game code has been recompiled yet.

The app exists (`android/`): it builds on a Mac from SotC-Android's runtime and renderer, recompiles the test programs on the Thor, and starts the game renderer there. Measured on the Thor's Adreno 740 (2026-12-22):

| | Built-in driver (Qualcomm 512.676.53) | TurnipZ 0.5.0 (Mesa 27.0.0-devel) |
|---|---|---|
| Game renderer starts | **No**: one of its own shaders does not link | **Yes** |
| 64-bit integers in shaders | No | Yes |
| Barycentrics (`VK_KHR_fragment_shader_barycentric`) | No | No: the slower geometry shader is used |
| Import of game memory (`VK_EXT_external_memory_host`) | No | No |
| Video memory it reports | 14.8 GB | **3.5 GB** |

**The game (2026-12-22, version 0.3.0).** C1 is done: all 59,721 functions of SotC EU 1.00 translate (4.0 million instructions, no unsupported one); the whole game compiles in 1 minute on the Mac and 5 on the Thor, and two lift bases give the same library byte for byte. With the JIT the game starts, plays its intro and reaches gameplay in front of the Shrine, with our own Turnip build (`android/build-turnip.sh`), whose barycentrics work on the Adreno 740.

Frame rate there, camera still, 16 GB Thor (`tools/bench-game.sh`, last 8-10 s of a run, one run each):

| | FPS |
|---|---|
| TurnipZ 0.5.0, 1280x720 (geometry shader for barycentrics) | 10-11 |
| Our Turnip, 1280x720 | 14.0 |
| Our Turnip, 960x540 (the default) | 15.9, 16.7 |
| Our Turnip, 640x360 | 17.8 |
| Our Turnip, 960x540, sun shadows, bloom and blur off | 18.4, 18.5 |

The GPU is the limit (93 % busy). Per frame at 1280x720, `SOTC_GPU_TIMES`: G-buffer 24 ms, compute 17 ms, depth pass 15 ms, shadow maps 10 ms, the rest about 7 ms. No difference: far shadows reused, x86 memory order off, less grass, a larger texture budget; worse: `gmem`. The user asks for 60 FPS: 16.7 ms for all of it. Realistic order: 30 stable first (culling of triangles before the G-buffer and depth passes, cheaper shadows), then frame generation for 60 shown frames. The Dark Souls III port reaches 40-58 on the same chip with that kind of work.

**Goal:** our own open-source repo: one Android app that recompiles PS4 games from the user's own dump, on the device, with a profile per game. First game: Shadow of the Colossus (SotC) on the AYN Thor.

## Decisions

| Topic | Decision | Why |
|---|---|---|
| Recompiler | Build on ducvd89's rebuild tool: FEX decodes x86, LLVM emits ARM64 | Runs on the Thor today, has instruction tests, already moved to a second game |
| Not chosen | PS4Recomp as the base; a decoder from scratch | PS4Recomp targets Apple and Metal; from scratch discards years of x86 edge cases |
| Runtime and renderer | Start from AjncSystem's SotC-Android (shadPS4-derived), as one unit | The only base with SotC's fixes working on Android |
| CPU backends | Two: AOT (the product) and FEX JIT (reference, and a way to play before AOT is ready) | A wrong picture can then be blamed on CPU or GPU. Chosen per launch, never mixed mid-game in v1 |
| Game support | JSON profile + small reviewed adapter | Core never names a game |
| Licence | GPL-3.0-or-later | The recompiler is v3-or-later; the rest we need is v2-or-later |

## How general the recompiler already is

- Bloodborne ties are mostly in the UI, PKG import, game checks and `variants/`. A few sit lower: fixed module names, a runtime library name, and an address window chosen around Bloodborne's constants.
- Dark Souls III needed **10** patch files in the compiler. The first five fix jump tables, add SSE4.2 string instructions and add memory-ordering levels: all useful to any game.
- The same port has **339** patch files for the app, runtime and renderer. **That is where each new game costs effort**, not in the compiler.

## Repo layout (target; folders appear as their code does)

```
compiler/          library + CLI: inspect, compile, verify, resume
image/             one linker for eboot + modules, typed manifest
cpu/{abi,aot,jit}  neutral thread/call/fault interface, two backends
runtime/ps4/       kernel, threads, memory, files, audio, pad, saves
graphics/          PS4 GPU → Vulkan, Adreno driver layer
android/           library app, import, build progress, second screen
profiles/          schema + one manifest per game build
adapters/sotc/     SotC-only code, kept out of the core
tests/             synthetic PS4 programs, no game data
```

A profile holds: title and exact file hashes, module order, required system calls, extra code entry points, memory-ordering ranges, hook IDs, graphics workarounds, controls, test evidence. Never game bytes or scripts.

## Two tracks

**Track C: the recompiler** (starts now, needs no game or Thor)

| Gate | Pass |
|---|---|
| C0 | Two synthetic PS4 programs with different modules and layouts compile and run correctly on ARM64; the core builds with zero profiles |
| C1 | Full census of SotC's code: unknown instructions, unresolved jumps, fibers, self-modified pages |
| C2 | SotC boots on AOT. Fibers must work without FEX (today's fiber code uses FEX's registers) |
| C3 | Same app, same route, only the CPU backend changed: no missing code, no new crashes; AOT becomes default if it wins on stutter, energy or frame time |

**Track G: SotC on the Thor**

| Gate | Pass | If it fails |
|---|---|---|
| G0 | Existing SotC app with an Adreno 7xx driver reaches a controllable Shrine | Find out which layer failed: driver, CPU, modules or graphics |
| G1 | Our own source build, with our own driver build, does the same three times from cold | No working 740 driver path: reduce to a driver test case first |
| G2 | Repeatable route measured hot: CPU threads, GPU time, memory, exit reason | – |
| G3 | First colossus, save and reload, three 30-minute runs without a crash | Drop that RAM tier or that quality level |
| G4 | Hot, sustained: average ≥29.5 FPS, 99 % of frames ≤50 ms, three 60-minute runs | Ship as experimental, no "stable 30" claim |

**Join:** first public release = SotC through C3 and G3. An earlier FEX-only build is a developer preview, not the recompiler release.

**Then:** Dark Souls III (known to work on the Thor, known failures to learn from), then Gravity Rush Remastered (outside that family, so it tests the design honestly). We only call it "general" after the second game runs from the same app.

## Keeping it general without slowing SotC

- CI builds the core with no games and fails on title IDs or adapter includes in core code.
- Move SotC code into the core only when a synthetic test or a second game needs it.
- Upstream code lives on vendor branches with real history; our changes are normal commits. No patch-file stack.

## Risks, in order

1. **Adreno 740 rendering.** The renderer starts with Turnip (see Status), but no game has been drawn. The 830 path uses a shader feature that the tested Turnip does not offer on the 740, so the slower fallback is used; upstream has a Mesa patch for it (`android/patches/turnip`), written for the 830.
2. **Memory.** ~9–10 GB in total. Sharing game memory with the GPU to remove the ~2–2.8 GB copy was tried in every form upstream, including read-only, and ended in GPU loss or broken images. First target is the burst of new buffers and textures when changing area. 16 GB is the best test device, 12 GB is the real target, 8 GB is probably infeasible.
3. **Memory ordering.** x86 is stricter than ARM. The rebuild tool's default is loose; SotC-Android runs strict. Start strict, relax only with tests. Vector accesses are ordered inside a function, not across calls (`--vector-order=all` does that, at a cost): try it first when a game shows torn data.
4. **Licence of the audio mixer.** SotC-Android's `runtime_ngs2.c` comes from HayatoG/tlg_pc, marked only "GPL-2.0" with no "or later". It is not in our repo: that library is silent until we write our own mixer or get permission. Every other import gets the same check.
5. **FEX does not accept AI-written code.** Our FEX changes stay in our repo.
6. **Game-derived data.** No dumps, recompiled code, shader caches or shader recipes in the repo or releases.

## Where the two plans disagreed

| Point | Outcome |
|---|---|
| First draft: AOT gives ~14 % less CPU | **Wrong.** Partly run-to-run noise; a second test in the same file shows equal total CPU and FPS. Expect fewer compile stutters; anything more must be measured |
| First draft: read-only memory import is promising | **Wrong.** Already tried and failed |
| First draft: generalise when game two arrives | Changed: two synthetic programs and a no-games build from day one |
| First draft: stop if the upstream app already runs well | Dropped: the user wants their own recompiler |
| Second draft: JIT may stay the default even at release | Changed: allowed per game, but the first release must include a working AOT path |

## Closest project

[PocketRecast](https://github.com/Hcode91/PocketRecast) (GPL-3.0-or-later) also aims to be a general on-phone PS4 converter and starts from the same Bloodborne tool and app. From its GitHub page only: 28 commits, 0 stars, no compatibility list, one target title (CUSA53327), no mention of SotC or the Thor. Read its `docs/PLAN.md` and `docs/NATIVE_PORT_PLAN.md` before C0.

## Open questions

1. SotC dump: region and version? Are Dark Souls III and Gravity Rush Remastered available later?
