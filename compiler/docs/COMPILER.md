<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# bb-recomp: the compiler (FEX lifter, IR census, LLVM lowering, ARM64 object/.so, test runners)

Reference of the command line modes. How to build and run the tool for players is in the README and in docs/NATIVE_CPU.md; the
build of the developer tool is in the README ("Building from source"). Paths such as `out/eboot.elf` or `out/boot-linked.bin` are the game image
files the tool makes from your PKGs (`--keep-work`); `gpu/`, `cpu/`, `scripts/` and `tools/android/` name files of the Android port.

Lifts the game's x86-64 code with FEXCore's own front end (decoder, OpcodeDispatcher, IR passes), reports what
the FEX IR looks like (step 1), lowers it to LLVM IR and compiles it to an AArch64 object or Android `.so`
(step 2: `lower_*.cpp`, `codegen.cpp`, `compile.cpp`), and runs FEX's `unittests/ASM` through the same lowering
on the x86-64 host (`bb-recomp-asmtest`). Design and plan: `docs/STATIC_RECOMPILE_PLAN.md`; how the compiled
code runs: `docs/RECOMP_ABI.md`.

## Run

    bb-recomp --elf out/eboot.elf                    # census over all FDE functions -> out/recomp/
    bb-recomp --elf out/eboot.elf --dump 0x175340    # FEX IR of the function containing that vaddr
    bb-recomp --elf out/eboot.elf --scan --funcs funcs.txt   # function list only (checked against ehscan.py)
    python3 irclass.py <FEX>/FEXCore/Source/Interface/IR/IR.json out/recomp/ir_ops.csv

### Game functions against native x86 (`bb-recomp-difftest`)

    out/recomp-build/bb-recomp-difftest --elf out/eboot.elf --inputs 8 [--limit N --every K] [--func hexvaddr] [-v]

Every function of the eboot is run twice with the same random arguments: natively (the original bytes, mapped read-only in
this process at the lift base; in a forked grandchild under a seccomp filter that kills it on any system call, with a
20 ms timer) and lowered (FEX IR -> LLVM -> x86-64 -> ORC, in the worker). Return value, callee-saved registers, rsp, xmm0/1
and two 8 KB buffers (reached through pointer arguments and pointers inside the buffers) must agree. Calls and tail jumps
dispatch to other functions, compiled on demand, so call/return, `rip != retaddr`, jump tables and the gap units are
exercised too. Inputs where either side faults or times out are skipped (random arguments rarely form a valid object, and
calls into imports end in a jump to an unresolved stub); functions with `rdtsc` are skipped. Writes to the data segment
are allowed and undone after each lowered run. Result: `out/recomp/difftest.txt`.

Options: `--host armv8.2|armv8.4|armv9`, `--no-multiblock`, `--no-passes`, `--tso=<level>`, `--validate`,
`--no-gap-units`, `--jobs`, `--every N`. The process renices itself to 19 and uses at most 22 threads.
`--boot out/boot-linked.bin [--prx-dir <sce_module>] --module libc.prx` tests one module of the runtime's image (the functions of
`libc.prx`; calls may leave it). The native oracle is the real 80-bit x87 unit, while the lowering is FEX's reduced-precision x87: functions
with x87 code differ by design (status words, `fist` overflow results, extended precision), see "Where things stand".
`--dump-range <lo> <hi> <file>` writes image bytes for `objdump -D -b binary -mi386:x86-64`.

### Variants and hook slots (phase 4: patches and hooks without the fallback)

    bb-recomp ... --so out/aot/libbbaot.so --variants variants [--variant-report]

`--variants` takes catalog files or directories of `*.txt` (repeatable). A catalog lists patch *groups* (`group <name> [excl=<set>]`, `w <vaddr> <bytes>` over existing code,
`c <vaddr> <bytes>` for new code such as the cheats' cave) and native hook sites (`hook <vaddr> <len> <snap|regs> [skip] [resume=...]`); format in `src/variants.h`. For every function the groups
touch, and every consistent subset of them, the function is lifted again from the patched bytes and exported as a variant the runtime selects by the hash of the bytes it finds; every hook site gets a slot test in the units that
hold it. Design: `docs/RECOMP_ABI.md` ("Variants", "Hook slots"); what writes the game's code and how each writer is handled: `docs/RECOMP_HOOKS.md`.

The catalogs are generated from the sources of the Android port and checked in (they hold addresses, patch bytes and our own hook declarations, no
game code). Regenerating needs the main project checked out (`--main-repo <path>` or `BB_MAIN_REPO`) and, for most, the eboot / linked image made
from your PKGs (see the README):

    variants/gen_patch_parts.py --main-repo M > variants/patch-parts.txt   # M/tools/android/build_patch_parts.py (needs the eboot)
    variants/gen_bbsc.py        --main-repo M                              # bbsc-patches.txt + hooks-bbsc.txt (M/gpu/bbnet20; needs the eboot and bbsc_sites)
    variants/gen_hooks_shim.py  --main-repo M > variants/hooks-shim.txt    # M/gpu/shim/bbport_guest_hooks.cpp
    variants/gen_patchers.py    --main-repo M                              # patchers.txt + hooks-patchers.txt: runs the frame rate, display, guard and engine fix patchers (needs the image)
    (each has --check: exit 1 when the catalog is out of date)

Tests: `bb-recomp-asmtest --null-selftest` (a call whose return block stores to / loads from address 0, the game's panic: the unit must run the block and fault there, not return at the call-return address; needs `null_pointer_is_valid` on the units), `bb-recomp-asmtest --cpuid-diff` (the native CPUID model of the FEX-free runtime, cpu/guest_cpu_cpuid.h, against FEXCore's own over every function and sub-leaf; only in the Bloodborne-Android tree), `bb-recomp-asmtest --granular-selftest` (a unit entered at every instruction boundary of a granular function, flags from the context, a non-boundary refused),
`bb-recomp-asmtest --variant-selftest` (a patched function and a cave compiled as variants, run in the in-process JIT, hashes and alternatives checked),
`bb-recomp-asmtest --hook-selftest` (a hook callback fires, edits registers, flags survive, resume points in the middle of a block and at block entries, return, dispatcher jump, loops),
`tests/run_aot_patchers_test.sh` of the main project (the patchers' hook slot callbacks against the semantics of the stubs they replace), `tests/run_aot_variants_test.sh` (the runtime's classification of functions, redirects, un-dirtying and hook slots on synthetic tables) and `tests/run_guest_code_hooks_test.sh` (the shim's slot path).

On the real image (the eboot ELF and `boot-linked.bin` that `--game <dump> --keep-work` leaves in `<out>/.bbwork/`, and the dump's `sce_module`; set `BB_ELF`, `BB_BOOT`,
`BB_SCE_MODULE` or put them in `out/`): `tests/run_recomp_device_regressions.sh <sce_module>` (the lowering fixes found on the Thor and on the real image: the null store after a panic call keeps `null_pointer_is_valid`; a packed constant must not be
relocated as an image address, a spin-wait load must be volatile) and `tests/run_aot_entries_check.sh` (the guest addresses the Thor logged as misses are covered by
units or granular entries; `--extra-entries`, `--check-entries`, `--dump-units`, `--units-only`; about 2 s, no code generated).

Sanitizers: `cmake ... -DBB_RECOMP_SANITIZE=address,undefined` builds the tool and the test tools with ASan and UBSan (FEXCore itself uncovered). Under ASan the default image base 0x200000000 and the tests'
low fixed addresses lie in ASan's shadow gap: use `--base 200000000000` (bb-recomp; it is a different base from the default and gives the same library only for bases that relocate the same constants, see docs/NATIVE_CPU.md, "The lift base"), `--high-addresses` (bb-recomp-difftest) and `ASAN_OPTIONS=detect_leaks=0:protect_shadow_gap=0`.

### Gaps: granular entries, the misses log, `--extra-entries` (phase 6: native only, no FEX fallback)

The runtime logs every guest address no unit covers (`files/bbport/logs/aot-misses.log`) and, with `BB_AOT_STRICT=1` (always in the `BB_AOT_ONLY` runtime), stops there instead of
running FEX (docs/RECOMP_ABI.md, "Misses, strict mode and the misses log"). The tool closes gaps in two ways:

    --granular off|jumps|all   units of a granular function can be entered at every instruction boundary they hold (dynamic jump targets inside a function). Default `jumps`: the
                               functions with a table-like indirect jump the lifter could not resolve for sure; --granular-funcs <file> adds more
    --extra-entries <file>     addresses to make unit entries: a misses log as it is, or one hex address per line

The loop for a tester's report: take the `miss +0x...` lines of `aot-misses.log`, rebuild with them, redeploy the `.so`:

    nice -n 19 out/recomp-build/bb-recomp --elf out/eboot.elf --boot out/boot-linked.bin --prx-dir <game>/sce_module --target aarch64 --so out/aot/libbbaot.so -O1 \
        --variants variants --extra-entries aot-misses.log --ndk <ndk>      # prints how many addresses were new units, mid-function units, or rejected

and to check a list without compiling (about 2 s):

    out/recomp-build/bb-recomp --elf out/eboot.elf --boot out/boot-linked.bin --prx-dir <game>/sce_module --units-only --extra-entries aot-misses.log \
        --check-entries 20,210ebc0,23a9c9c --dump-units out/units.txt     # each address: unit entry | granular entry | case of a resolved jump table | NOT COVERED (exit status 3)

`--dump-units` writes the unit table (`unit <entry> <end> <extra> <function> <granular>`), the granular functions and the weak (unresolved or only scanned) indirect jumps with the reason.

Each unit lowers its own copy of a jump table, so the jump counts as resolved only when every unit that holds it can take every case: a case that one unit
lacks (it could not resolve the table that a later unit of the function did, or the case lies before its entry) is an exit to an address inside the function,
which discovery makes an entry unit; until it is one the jump is weak (`resolved by another unit of the function only`) and the function granular. When the
walks back from a jump do not find the table base (a base kept in a register across a loop, set before it and again on the way back to its head), it is taken
from the definitions that reach the jump over every path of the unit, when they all are the same `lea reg, [rip+T]`; a bound counts with it only when the strict walk found it.

The bound's `cmp idx, N` may sit up to 16 instructions before its `ja`/`jae`, with only flag-preserving instructions between them: moves, `lea`, and SSE/AVX
instructions other than the ones that set EFLAGS ((v)(u)comis*, (v)ptest, vtestp*, (v)pcmp[ei]str*; x87 is never counted). clang schedules runs of vector
arithmetic there (DS3 +0x89d830: ten `vmulps`/`vhaddps`/`vextractps` between `cmp rcx, 7` and `ja`); a bound missed that way left the table only scanned,
the function granular, and its cases to the dispatcher. DS3: 72 more tables bounded (3,609 bounded + 29 scanned), 28 granular functions (was 94).

### The runtime's image: eboot + linked modules, discovery, secondary entries

    bb-recomp --elf out/eboot.elf --boot out/boot-linked.bin [--prx-dir <game>/sce_module] ...

`--boot` lifts the flat memory image the runtime builds (`scripts/link_modules.py`, format BBPROBE5: the eboot, then `libc.prx` at
image `+0x56e0000` and `libSceFios2.prx` at `+0x57c0000`; the .prx files are plaintext SELFs, so nothing needs decrypting), so
every unit address is relative to the one image base and the `.so` has one unit table for all three modules. The boot file also
carries the import names and relocations, which discovery needs. `--elf` then only supplies the eboot's program headers. Without
`--boot` (plain `eboot.elf`) there are no relocations and no setjmp detection. The module names come from `link.json` next to the
boot file. Steps before lifting (each prints a line): the non-FDE entries (module starts, PLT stubs), discovery
(`--no-discovery`), landing pads and setjmp sites (`--no-secondary`). Switch tables are resolved unless `--no-switch-tables`.
`--game-dir <game folder>` replaces `--elf` and `--prx-dir` (it reads `eboot.bin` and `sce_module/*.prx` for their program headers; the module names default to libc.prx, libSceFios2.prx without `link.json`) and, with `--so`, writes `libbbaot.json`; with `--progress`, `--resume` and `--clean-work` it is the phone build (docs/NATIVE_CPU.md, "The phone build"). The lift base (`--base`) defaults to `0x2b00000000`, valid on 39-bit address spaces. `--no-dirty-check` drops the per-unit `bbr_dirty[]` test (default on, +8.5 % `.text`). `--target x86_64 --so` links a PC runtime library with clang+lld. `--resume-entries` adds the resume switch to every unit (docs/RECOMP_ABI.md). `bbr_image_hash` is the FNV-1a of the flat image.

Compile resources: `--plan-only` prints the plan; the shard and worker counts follow the available RAM (`--mem-fraction`, default
0.6; `BBR_FAKE_MEM_GB=12` pretends a smaller PC). `BBR_DEBUG_JUMPS=1` prints the instructions before every indirect jump.

### Memory ordering (`--tso=off|mono|full|paranoid`, `--tso-ranges`)

x86 keeps the order of a thread's stores and of its loads (TSO); ARM does not, and LLVM treats plain loads and stores as free of data races,
so it may hoist, forward, reorder or drop them. The level says how guest memory accesses are lowered, per function:

| level | operands that are not RSP-based, 1/2/4/8 bytes (x87 too) | RSP-based operands, push/pop, 10-byte x87 and vector element accesses | 16-byte vectors | `rep movs/stos` |
|---|---|---|---|---|
| `off` | plain `ldr`/`str` | plain | plain | plain |
| `mono` | monotonic atomics: still `ldr`/`str`, kept and kept in order by the compiler | plain | plain | plain |
| `full` (default) | acquire / release: `ldapr` / `stlr` | plain (vector elements: as 16-byte vectors) | plain, with barriers | `dmb ish` before and after |
| `paranoid` | as `full` | as `full` | two ordered 8-byte halves | as `full` |

- A function above `off` is lifted with FEX's forced TSO ops (`LoadMemTSO`/`StoreMemTSO` for every operand that is not RSP-based, which is FEX's
  own stack exemption); the lowering then picks the access from the unit's level. An `off` function is lifted and lowered exactly as before the
  levels existed, so a build that is `off` everywhere is byte for byte the old one.
- `ldapr`/`stlr` need a naturally aligned address (without LSE2 any unaligned one faults, with it one that crosses 16 bytes), and LLVM turns an
  under-aligned atomic into a library call. So an ordered access of 2, 4 or 8 bytes tests its address first (`tst x, #size-1; b.ne`); the unaligned
  path is FEX's half barrier: `ldr; dmb ishld` for a load, `dmb ish; str` for a store. `--tso-unaligned=trap` leaves the test out (the runtime
  would have to emulate the faulting instruction; nothing does yet).
- **Float runs** (`full`; `--no-float-runs` turns them off). There is no acquire load into a vector register before Armv8.9, so an ordered float
  load is `ldapr w; fmov s, w`. The ordering costs nothing on the Thor, the `fmov` does: a 4x4 multiply takes 45 ns with it and 16 ns without on the
  Cortex-X3. So 16 or more scalar float loads with no other ordered load, atomic, call or exit between them (4 or more when they are a loop of one
  block) are loaded with `ldr s`, and one `dmb ishld` follows the run. The run stays behind what precedes it and before what follows it; only the
  order of the float loads of one run among themselves is given up. `order_torn_reads` in `tests/recomp` tests the barrier.
- **Vector accesses** (`full`; `--vector-order=off|unit|all`). They stay `ldr q` / `str q`: two ordered halves could tear a value that x86 reads in one
  piece. A `dmb ishld` stands between a vector load and the next integer load or atomic, a `dmb ishst` between an ordered store and the next vector
  store, outside loops that hold only vector accesses. Without them the AYN Thor read torn data in 8 to 24 % of the snapshots of a sequence lock
  (`order_torn_vectors` in `tests/recomp`).
  - Not kept: the order of vector accesses among themselves, and with `unit` (the default) the order across a call or return, such as a sequence
    lock whose vector copy is a function of its own. `all` keeps that too.
  - Cost on the Thor's Cortex-X3: none for a vector matrix multiply and array loops with `unit`, 85 % for the multiply with `all`. A skinning loop
    (an integer load, vector loads and a vector store in each step) takes 0.25 ms instead of 0.09 ms with either.
- Target features: `+rcpc` in every build (an acquire load is `ldapr`, not the much stronger `ldar`). `--host armv9`, or `+rcpc-immo` appended to
  a profile (`--host armv8.4+rcpc-immo`), adds `+rcpc-immo`: `ldapur`/`stlur` take an offset and save an `add`. Only for a target that has
  them; they are undefined on a Cortex-A76 (Galaxy S10). **Do not use it on the AYN Thor**: it has them, but on its Cortex-X3 `ldapur` near an
  `stlr` is as slow as `ldar`, three times slower than `ldapr` in float code (measured 2026-12-22).
- `--tso-ranges <file>`: per-function levels over the default. Lines are `[miss] +<hex>[-+<hex>] [off|mono|full|paranoid]` (the syntax of
  `--extra-entries` plus a level word; no word means `full`; `#` comments). An address names the function that holds it, a range the functions
  that start in it; the last matching line wins. The shard keys of `--resume` hold the levels of the shard's functions, so a changed range
  file rebuilds only the shards it touches.
- `--lock-dmb`: a `dmb ish` after every `lock` operation (diagnostic: on x86 a locked operation is a full barrier; an LSE atomic is not one for
  the accesses around it).
- The compile summary names the level, the range file's SHA-256, the feature string and the counts (atomic loads and stores, alignment tests,
  barriers); `libbbaot.json` of a build that is not `off` everywhere gets `tso`, `tso_ranges_sha256`, `tso_unaligned`, `target_features`.
- Tests: `bb-recomp-asmtest --tso=<level>` and `bb-recomp-difftest --tso=<level>` run the same tests through that level's lowering on the
  x86-64 host (values, not ordering: x86 hardware is TSO).

### What x86 promises and a build keeps (`tests/recomp/x86_rules.py`)

`tests/recomp/run.py --device` runs 42 races between two to four threads of x86 code on every kind of core of the AYN Thor
(`programs/litmus.c`) and counts outcomes that x86 forbids. The same races must go wrong in builds with `--tso=mono` and `off`, so the test can fail.
Results of 2026-12-23: forbidden outcomes of the worst race of a group, over 12 runs of 0.4 to 1.5 million tries (`full` and `all`
ran 24 more times: the zeros stayed zero).

| Races (start of the name) | `off` / `mono` | default (`full`, `unit`) | `--vector-order=all` | `paranoid` |
|---|---|---|---|---|
| `order_`: integers, floats, unaligned, across a line or page, `rep`, x87 copies, IRIW, two writers, spin loops, vectors against integers in one function | 214,000 | 0 | 0 | 0 |
| `order_buffer_`: a store, then `mfence` or a locked operation (also one that fails), then a load | 0 (the instruction itself orders) | 0 | 0 | 0 |
| `call_`: an integer and a vector access with a call or return between them | 793,000 | **177,000** | 0 | 0 |
| `loose_stack_flag_`: a flag in a thread's own stack frame, whose address another thread has | 264,000 | **226,000** | **177,000** | 0 |
| `loose_vectors`, `loose_vector_float`, `loose_float_run`: vector or float accesses among themselves | 206,000 | **124,000** | **164,000** | 0 |
| `whole_torn_16`: an aligned 16-byte vector in one piece | 0 | 0 | 0 | **457,000** |

What a game would see, and what to do:

- **A call between vector and integer accesses.** Half-new data after a lock-free flag or sequence number, when the copy is a function of its own (a
  `memcpy` with vectors is one). The build has `str q0, [x8]` at the start of the callee and `ldr q0, [x8]; ...; ret` with nothing around it; `all` puts a
  `dmb ishst` before the first and a `dmb ishld` after the second. **Use `--vector-order=all` for a game until its code is known not to need it.**
- **A flag in the own stack frame.** A thread hands out work with the address of a local "done" variable, waits for it, and then reads old results; or it
  sets such a flag and the other thread reads old data. The store is `stlr x14, [x29]; str x14, [x16]` (the second one, the flag, may be seen first), the
  load `ldr x7, [x16]; ldapr x19, [x19]`. FEX's JIT makes the same exception for RSP. No option but `paranoid` orders it: give the function that level
  with `--tso-ranges` (measured: 0 in 4 runs). A flag that is reached through a pointer, as in a wait function that gets its address, is ordered.
- **Vectors and float runs among themselves.** Seen only when the flag itself is a vector or a float of a long run. `--no-float-runs` orders the floats (0);
  vectors need `paranoid`, which can tear a 16-byte value. No level keeps both promises.
- **Locked operations across 16 bytes** (`programs/split.c`). x86 does them in one piece, ARM64 has no instruction for it: recompiled code stops with
  SIGBUS. Inside 16 aligned bytes any address works. Nothing emulates the others yet; the app's SIGBUS handler only knows the JIT's code.
- Without the vector barriers (`--vector-order=off`) `order_vector_flag` goes wrong 410,000 times in a run: the default's barriers do work.
- `--lock-dmb` changes nothing: the same races go wrong with it, and none of the locked ones without it. An acquire-release atomic is ordered with what follows it in ARM's current memory model.

Floating point (`programs/floats.c`): 940 values, 870 as on x86-64. The other 70 are in `tests/recomp/floats_known.txt` with both values, and any other
difference fails. AVX lanes, upper halves (cleared by VEX instructions, kept by SSE ones, also across calls), signed zeros, compares, and all four
rounding modes of SSE and AVX are right. Different, and accepted:

| Difference | What a program can see |
|---|---|
| x86's own NaN (0/0) has its sign bit set, ARM's has not | Only the bits: `movmskps`, printing, hashing. It stays a NaN |
| A quiet and a signalling NaN together: x86 gives the first, ARM the signalling one | Only the payload of a NaN |
| Flushing of denormals: one switch for operands and results (no FEAT_AFP on the Thor) | Nothing when MXCSR has both bits or neither (the PS4's fibers start with both); with one bit, denormals are kept or flushed wrongly |
| A product that rounds up to the least normal number is flushed | 0 instead of 2.2e-308, very rarely |
| x87 registers are doubles | 53 bits instead of 64: `long double` is a `double`, and **an 8-byte integer copied with `fild`/`fistp` loses its low bits above 2^53** |
| `fistp` of a NaN or a number out of range | The largest number or 0 instead of the least (16 bits: the low half) |
| `fldcw` also sets the rounding of SSE, and MXCSR that of x87; the last one wins | Wrong last digits after x87 code that changes its rounding and does not put it back |
| x87 exception flags and signalling NaNs | `fnstsw` shows no divide by zero |

The reference on a Mac is Rosetta. On x86-64 Linux, so in the pull request check, the original code runs on the CPU itself and the same table must hold
there: `x86-64 reference:` in the log names the CPU. Results that the manuals leave open (`rcpps`, `fsin`, undefined flags) are not tested.

### LLVM modes

    bb-recomp --elf out/eboot.elf --emit-ll 0x175340 f.ll        # LLVM IR of one function (all its units), before optimisation
    bb-recomp --elf out/eboot.elf --emit-ll all out/ll/g.ll --limit 2000
    bb-recomp --elf out/eboot.elf --func 0x175340 --obj f.o --shards 1 -O1   # one function to an AArch64 object
    bb-recomp --elf out/eboot.elf --obj out/obj/game.o --shards 64 -O1       # everything: game.000.o ... game.063.o + game.table.o
    bb-recomp --elf out/eboot.elf --so out/so/libbbaot.so -O1                # compile and link with the NDK's ld.lld
    bb-recomp ... --target x86_64                                            # same code for the PC (the test runner uses this)

`--shards N` (default 64; 1 for `--emit-ll`) splits the functions into N modules of equal code size, compiled on up to 22
threads at nice 19. The pass pipeline has no interprocedural passes (SROA/mem2reg, EarlyCSE, InstCombine, SimplifyCFG, DSE;
GVN and a second round at -O2). `--verify-llvm` runs the LLVM verifier on every module. A summary goes to stdout and
`out/recomp/compile.txt`: counts, CPU time per phase, `.text`, peak RSS, and the IR ops that still become `bbr_trap`.
`--flags-at-calls` and `--no-callee-saved` switch off two ABI shortcuts (RECOMP_ABI.md).

### ASM tests (`bb-recomp-asmtest`)

    out/recomp-build/bb-recomp-asmtest                      # every unittests/ASM test -> out/recomp/asmtest.txt
    out/recomp-build/bb-recomp-asmtest --filter Primary/ -v # a subset, one line per test
    BBR_DUMP_IR=1 BBR_DUMP_LL=1 out/recomp-build/bb-recomp-asmtest --filter TwoByte/0F_F5   # FEX IR and our LLVM IR of one test

Each test runs in a forked child (the tests map fixed addresses): nasm assembles it the way FEX's CMake does, the code is
lifted with the front end, lowered, compiled for the host with LLVM ORC, run on a default `CPUState` until `hlt`, and
`RegData` is compared. Skipped without trying: MMX/3DNow (27), self-modifying code, 32-bit, SHA/CLZERO/RAND
tests, FEX's own disabled and known-failure lists.

x87: FEX tests it in two modes. `unittests/ASM/X87` and every other x87 test without an `Env` key expect FEX's default x87 (80-bit
precision, `X87ReducedPrecision=0`); `unittests/ASM/X87_F64` (and the tests with `"Env": {"FEX_X87REDUCEDPRECISION": "1"}`) expect the
reduced mode, where x87 runs as F64 (`X87F64.cpp`, `x87StackOptimizationPass.cpp`). The game runs reduced (`tools/android/fex-compatible.json`:
`X87ReducedPrecision=1`, `TSOEnabled=0`, `Multiblock=1`) and the lifter sets exactly that (`lifter.cpp`, `setConfig`), so the reduced
tests are the ones that apply and are counted in `TOTAL`. The 80-bit ones still run, in the category `x87 80-bit (info)` outside the
totals: they check extended significands in MM registers, x87 exception flags and 80-bit rounding, which the reduced mode does not
have by design (the game never needs them).

### x87 helpers (`helpers`)

Ops with no sensible inline form call `bbr_x87_*` functions: the 80-bit memory conversions of reduced mode (`fld/fstp tbyte`: `F80CVT`,
`F80CVTTo`), the integer and BCD conversions, and the F64 transcendental and remainder ops (`F64FPREM/FPREM1/SCALE/F2XM1/FYL2X/FYL2XP1/ATAN/TAN/SIN/COS`).
They are FEX's own fallback handlers (`F80Fallbacks.h`, MIT) over the SoftFloat 3e that FEX bundles (BSD-3; a subset is copied to
`helpers/softfloat`, see `helpers/NOTICE`), as plain C. `bb-recomp` compiles `helpers/bbr_x87_all.c` for the target with that target's own clang
(`--ndk` clang with `--target=aarch64-linux-android30`; the system clang for `--target x86_64`), writes it as `<out>.helpers.o`, and
links it into the `.so` (with libm as `DT_NEEDED`, `--helpers-dir` to use other sources). The runtime provides nothing for them
(docs/RECOMP_ABI.md, "x87 helpers"). The test tools link the same file and register the symbols with the in-process JIT.
`helpers/test/test_x87.c` checks the conversions against the host's x87 unit (6.4 M random and edge-case values, 4 rounding modes): 0 mismatches
(only unnormal 80-bit encodings differ).

## Delta rebuild: compiler version, shard keys, catalog hash, build manifest

The phone rebuilds `libbbaot.so` when the hook or variant catalog changes. The goal is that it recompiles only the shards the change reaches, and that the library is byte-identical to a full build.

**Compiler version (`BBR_COMPILER_VERSION`, `src/version.h`).** A string bumped **by hand** whenever the code the tool generates for the same input changes: the FEX lifter or its options, the lowering (`lower_*.cpp`), the optimiser or code generator
settings, the LLVM version, symbol naming, the shard split. A change to the catalogs, the UI, the app or the tool version alone does not bump it. It replaces the tool version in the `--resume` key and is stored in `libbbaot.json` (`compiler_version`)
and in the build manifest. Forgetting a bump makes an old object look current: when in doubt, bump.

**Stable hook references.** A unit does not know where its hook sites are in the catalog. It reads and calls the slot through the symbol `bbr_hook_slot_<hex vaddr>` (hidden, one per site) and passes the callback `k = (&bbr_hook_slot_<site> - &bbr_hook_slot) / 8`,
computed at run time on the (cold) path that is only taken when the slot is set. Only the table object defines those symbols, as aliases of `&bbr_hook_slot[k]`, `k` = position of the site in the merged catalog (sorted by address). The runtime ABI is unchanged
(`bbr_hook_sites[]`, `bbr_hook_slot[]`, the callback `(GuestState*, k)`, ABI version 2). Inserting a site shifts `k` in the table only. Everything else in a shard that carries a number is already position independent: units are named by address, `bbr_dirty` indices come from the unit set (image dependent, not catalog dependent).

**Shard key (`--resume`, `.stat` files).** `key = FNV-based 128 bit hash of`:
global part: compiler version, image hash/size, lift base, target, optimisation level, CPU and features, lowering and lift options, the shard count and function count, the unit set, the granular functions, the function list, and whether the catalogs declare any hook site at all
(with hooks the lowering takes other paths in every unit); per shard: its index, its function range and function list, and the hook sites (address and resume points, not index, length or flags) whose address or resume point lies in the shard's code: the address hull of its functions and of the units
they produce (a unit may run past its function). What a shard's code depends on outside its functions, found by the audit: the unit set (direct calls go to any unit, `bbr_dirty` indices, `isKnownUnit`), the granular set, the function list, the image bytes (jump tables, relocated constants),
all in the global part; the catalog only through hook sites (`forceGuestOpcode` at the site and its resume points, the slot test, the block split at resume points). Variant patches never enter a shard (variants are separate objects built from patched bytes). The shard boundaries come from the function sizes and the shard count only, so a catalog change does not move them.
A `.stat` file also holds the SHA-256 of the object. On start the tool decides which shards are kept (key and object size match; with a manifest, also the object hash) *before* any work, prints `reuse: N of 64 shards kept ...`, and counts only the rebuilt shards in the progress (`BBR-PROGRESS compile`).
The table object, the variant objects, the x87 helpers and the link are rebuilt every time (measured on the PC: variants 4.4 s CPU on 22 threads, table 1.0 s, link 0.3 s); variants are batched by size with global numbering, so they are not keyed.

**Catalog hash.** 64-bit FNV-1a (offset 0xcbf29ce484222325, prime 0x100000001b3) over the catalog files of `--variants` (a directory: its `*.txt` files) in the order of their file names (bytewise, ties by full path). For each file it feeds: the file name without directory, one 0 byte, the file's bytes exactly as stored, one 0 byte.
Printed as 16 lowercase hex digits by `bb-recomp --print-catalog-hash --variants <dir>`; no catalog files: `cbf29ce484222325`. It is `catalog_hash` in `libbbaot.json` and in `variants/CATALOG_HASH` of the package (written by `package.sh`, `package-windows.sh`, `arm64/package-android.sh`). A library whose `catalog_hash` differs from the bundle's was built from an older catalog.

**Build manifest (`--manifest-out <file>`, `--manifest <file>`).** A text file a PC build writes (needs `--resume`) and a phone build can read: `compiler`, `image <hash> <size> <base>`, `catalog`, `options` (the global key), per shard `shard <k> <first function> <end function> <key> <object size> <object sha256>`,
and `so <size> <sha256>`. Function indices, counts, keys and hashes only: no code and no game bytes. The manifest is ignored when the compiler version, the image or the shard split differ. Otherwise: (a) a kept shard whose key is the manifest's must have the manifest's object SHA-256, else it is rebuilt (`manifest: shard k: ...`);
(b) the shards to rebuild are known up front (exact progress); (c) a rebuilt shard with the manifest's key that comes out different prints `MANIFEST MISMATCH`; after the link, if catalog, options and every shard match the manifest, the library's SHA-256 must be the manifest's, else `MANIFEST MISMATCH` with both hashes
(the build still succeeds: it is the library the tool built, the message says it differs from the PC's). Not done: taking the scan, discovery and unit tables from the manifest (they cost about 8 s of one core on the PC for the whole analysis including the pre-pass lift, against 15 s wall for the delta: not worth a second source of truth).

## How it works

- `elf_image.cpp`: maps the PT_LOAD segments at `base + vaddr` (default base 0x200000000: vaddr 0 cannot be
  mapped). FEX decodes from host memory at the guest RIP, so IR addresses are `base + vaddr`; the lowering
  subtracts the base.
- `fde_scan.cpp`: `.eh_frame_hdr` table of every module -> 162,959 + 2,814 functions (the eboot list is identical to `ehscan.py`);
  `addNonFdeEntries`: module starts and PLT stubs. `elf_image.cpp`: the ELF loader and the boot-linked image loader.
- `jumptable.cpp`: recognises `cmp/ja; lea; movsxd; add; jmp` (and variants) in the decoded instructions of a unit and reads the
  rel32 table (to the bound, or without one to the first entry that is no code address, the start of another table of the function (the next `lea` target) or the end of the function). The lifter adds the case targets (and in-function branches the decoder would not follow, > 4 pages ahead) as block
  entries and decodes again until nothing new appears; the lowering turns the `jmp` into an LLVM `switch`.
- `discover.cpp`: code without an FDE (relocation pointers, `lea`, branch targets outside every function), to a fixpoint.
  `eh_frame.cpp`: landing pads from the LSDAs, setjmp call targets from the boot file's imports.
- `lifter.cpp`: per function, `SetupDecodeInstructionsAtEntry` + `DecodeLoop` (multiblock, bounded to the
  FDE range through the decoder's `SectionMax/MinAddress` and `QueryGuestExecutableRange`), then
  OpDispatchBuilder per instruction, `Finalize`, and the passes. This repeats `ContextImpl::GenerateIR`
  (Core.cpp:521) because that runs FEX's PassManager, which ends in register allocation; LLVM wants the
  SSA IR before it. Passes run: `CreateX87StackOptimizationPass` and
  `CreateDeadFlagCalculationEliminination` (RedundantFlagCalculationElimination.cpp:751).
- Code the entry unit cannot reach (switch case bodies, only reached through the jump table) is found by
  sweeping the uncovered bytes and lifted as extra units.
- Failures are caught per function (signals and FEX asserts longjmp back; the unit is rebuilt).
  Release FEX compiles its asserts out, so use `--validate` for IR checks.

## Where things stand (2026-10-24, step 2c)

- **ASM tests** (x86-64 host, -O1; step 2d: x87 enabled): 1755 pass, 5 fail, 192 not run because an op is still unlowered, 53 skipped:
  99.7 % of the tests that run pass. `bb-recomp-asmtest --resume-selftest` checks the resume entries (PASS). Every category
  except the unlowered-op ones is 100 %, with **X87_F64 149/150** (the reduced-precision x87 suite, 150 tests; the one failure,
  `D9_F0_02_F64`, expects f2xm1(0.5) = 0x3FDA827999FCEF32 but FEX's own handler is `exp2(x) - 1.0`, which is 0x...34 with every libm
  we tried: the test was added with an inline JIT sequence that this FEX version does not have, so the helper keeps FEX's handler),
  Primary 197/197, PrimaryGroup 152/152, Secondary 72/72, TwoByte 220/220, Atomics 12/12, ConstProp, Flags, REP/REPNE 67/67,
  OpSize 110/110, SSE4a 4/4, VEX 329/332, FEX_bugs 93/93, (top level) 16/17. The other 4 failures: `DAZTest` (denormals-are-zero needs
  FPCR.FIZ, FEAT_AFP) and `vcvtps2ph_rd/ru/trunc` (a half-precision conversion with a rounding mode other than nearest: LLVM's x86
  `fptrunc` ignores MXCSR; on ARM64 the rounding helpers set FPCR). The 192 tests not run need ops the game never uses (AVX2
  gathers and masked moves 105, string compares 39, FMA 14, AES/SHA/PCLMUL ~30). The 80-bit x87 tests (`x87 80-bit (info)`, outside the
  totals): 85 of 257 pass in reduced mode, `X87/` 56 of 214; of the 158 `X87/` failures 92 have an `X87_F64` sibling that passes (the reduced
  expectation of the same instruction) and 66 are precision, invalid-operation and status-word tests with no reduced counterpart.
- **Whole image (eboot + libc.prx + libSceFios2.prx, 182,663 functions, 184,695 units, 54.4 M IR ops)**: no lift failure; every
  module passes the LLVM verifier; **0 units contain a `bbr_trap`** (step 2c had 118 in libc.prx: `F80CVT` 104, `F80CVTTo` 82, `F64FPREM1` 6,
  `F64SCALE` 3, `NZCVSelectV` 1, now lowered: x87 helpers above, NZCVSelectV an LLVM select). Timings are in "Compile time" in
  `docs/STATIC_RECOMPILE_PLAN.md`: 62 s, 102.9 MB `.text`, 123.8 MB `.so`, 14.2 GB peak.
- **Discovery** (details in the plan, "Discovery"): FDE bytes reached from entries alone 92.00 % -> 98.84 % (the rest is padding and
  table data); 3,847 of 15,562 indirect jumps are jump tables and resolve (57 table-like ones do not; 8,848 are register tail calls,
  2,810 vtable tail calls); 692 landing pads, 132 setjmp return sites, 16,890 pseudo-functions (2.8 MB of vtable thunks and static
  initialisers that only data pointers reach, 816 PLT stubs, 2 module starts); call-return resume entries cost +23 % `.text` and are optional.
- **Differential test on the game** (`bb-recomp-difftest`, 6 inputs per function, all 162,959 functions, x86-64 host,
  -O1; re-run after jump tables became LLVM switches, with the same 30 mismatches as before): 60,795 functions agree on at least
  one input, 100,427 are skipped (every input faulted or timed out, mostly
  random arguments that are not valid objects), 1,436 skipped for `rdtsc`, 271 not liftable by the in-process lifter,
  **30 mismatch**. None is a lowering bug: 18 use `rcpps`/`rsqrtps` (x86 returns a 12-bit table estimate, the lowering
  computes 1/x; the code refines with a Newton step, so only the last bits differ), 2 differ only in the sign of a
  default NaN (x86 `ffc00000`, ARM `7fc00000`), 10 return host addresses (a tail jump into an import stub that
  allocates; the native and lowered runs live in different processes). One real bug was found and fixed on the way: LLVM
  23's x86 `x86-fixup-bw-insts` rewrites `movb 552(%rcx),%cl` to `movzbl` although the upper bits of rcx are live,
  which drops the old upper bits of a byte-merge such as `mov al,[rax+0x228]` (about 26 functions). The x86 host path
  now sets `-fixup-byte-word-insts=0`; the AArch64 backend is not affected.
- **Differential test on libc.prx** (`bb-recomp-difftest --boot out/boot-linked.bin --module libc.prx --inputs 8`, 2,164 functions): 852 ok,
  1,272 skipped (every input faulted or timed out), 7 rdtsc, **33 mismatch**, none in non-x87 code except one that stores a host
  address: 26 contain x87 instructions and 6 more call such functions (`fmod`/`remainder`-style `fprem1` wrappers, `fistp`, `fucomip`
  chains), where native x86 is the true 80-bit unit (status words 0x7200 against 0x3000, `fist` of NaN or overflow gives the integer indefinite
  natively and 0 / saturation in the reduced lowering) and the lowering is FEX's reduced x87; the last one is `__setjmp`-style code (`0x5733d76`)
  that saves its return address, a host address in the native run. An x86-64 run of the reduced x87 against a true oracle is the
  X87_F64 suite above. The eboot, re-run with `--every 8` (20,370 functions) after the change: 7,490 ok, 3 mismatch (xmm, the known `rcpps`/NaN
  classes), the harness no longer reports "not liftable" for functions that an earlier call had already compiled (`liftfail`: duplicate symbol).
- The lowering follows the Arm64 JIT op by op. Lowered: every op the census lists (204 of 424), the scalar and vector ops FEX's tests use,
  the x87 ops of the reduced mode, and the SSE4.2 string compares (`VPCMPISTRX`/`VPCMPESTRX`: inline vector IR specialised on the
  control byte, giving the value FEX's fallback handler returns; Dark Souls III's libc.prx uses them in `strncmp`/`strncpy`). Not lowered: the 80-bit F80
  arithmetic ops (`X87ReducedPrecision=0`: the game does not use it), AES/SHA/PCLMUL, FMA (`VFMLA*`), masked loads/stores and gathers.

## What the census found at step 1 (CUSA03173 eboot, armv8.4 profile, Multiblock=1, TSO off; before jump table resolution: see above for the current numbers)

- 162,959 of 162,959 functions lift cleanly; no failures, no crashes, IR validation passes on every unit.
  The whole image takes 0.32 s wall (6 s CPU), 37 M x86 instructions/s.
- 11.81 M x86 instructions: 9.39 M in entry units, 2.42 M in 39,566 extra units (2,525 functions).
- 61.2 M IR ops (5.18 per x86 instruction); 39.6 M (3.36 per instruction) without `Inline*` constants,
  block markers and `GuestOpcode`.
- 204 of 424 IR.json ops are used; 220 never appear (all F80, all crypto/AES/SHA/PCLMUL/CRC32, all F64
  transcendentals, 256-bit vectors, SVE masked ops, many NEON-specific vector ops; list in
  `out/recomp/ir_ops_unused.txt`).
- Coverage: 98.92% of FDE bytes are in lifted blocks. The rest is padding 0.18 MB and switch tables
  0.27 MB (rel32 tables sit in .text inside the FDE); 19 bytes undecodable.
- Without the extra units, only 92.0% of FDE bytes are reached: about 7% of the code is switch case bodies
  that need jump-table resolution or extra entry points.
- Host profile changes the IR by under 2% (armv8.2 62.2 M ops, armv9 61.2 M). The x87 and dead-flag passes remove
  13% of the ops (70.3 M without them). Single-block mode makes 1.6 M extra units, so Multiblock is the right
  setting. TSO adds 1%.

Top IR ops: LoadRegister 20.1%, StoreRegister 13.9%, GuestOpcode 12.6%, InlineConstant 9.2%, LoadMem 4.2%,
CodeBlock/BeginBlock/EndBlock 4.2% each, StoreMem 2.3%, EntrypointOffset 2.1%, Constant 1.9%, Push 1.7%,
CondJump 1.6%, ExitFunction 1.5%. Categories: StaticRA 36%, Misc 27%, ALU 21%, Memory 11%, Branch 4%,
Vector 1.3% (72 of 119 ops used). The full list is in `out/recomp/ir_ops.csv`, op sizes in
`ir_ops_by_size.csv` (no op is wider than 128 bits).
