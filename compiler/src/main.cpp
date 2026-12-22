// SPDX-License-Identifier: GPL-3.0-or-later
// bb-recomp: lifts the game's x86-64 code with FEX's front end. Step 1: IR census (no LLVM yet).
//   bb-recomp --elf out/eboot.elf                    census over every FDE function -> out/recomp/
//   bb-recomp --elf out/eboot.elf --dump 0x1234560   FEX IR of the function containing that vaddr
//   bb-recomp --elf out/eboot.elf --scan             just the function list
#include "census.h"
#include "discover.h"
#include "eh_frame.h"
#include "fde_scan.h"
#include "progress.h"
#include "version.h"
#ifdef BB_RECOMP_LLVM
#include "compile.h"
#include "bundle.h"
#endif
#include <chrono>
#include <cerrno>
#include <cinttypes>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#ifndef _WIN32
#include <sys/resource.h>
#endif

static void usage() {
  fputs("usage: macadamia-recomp --elf <eboot.elf> [options]\n"
        "  --boot <file>        boot-linked image (scripts/link_modules.py, out/boot-linked.bin): the eboot plus the linked\n"
        "                       system modules (libc.prx ...) at their image offsets, one image, one unit table. --elf then only\n"
        "                       supplies the eboot's program headers\n"
        "  --prx-dir <dir>      where the module files of --boot are; link.json next to the boot image names them in link order\n"
        "  --progress           machine-readable lines on stdout: BBR-PROGRESS <stage> <done> <total>, BBR-ERROR <message>, BBR-DONE <exit status>\n"
        "  --resume             keep every finished shard (its object and a .stat file next to the .so) and reuse those a restart finds for the same inputs\n"
        "  --clean-work         after a successful build delete the work files next to the .so (objects, .stat files, the stub and helper objects)\n"
        "                       SIGTERM / SIGINT stop the build at the next function boundary (exit status 143 / 130); the finished shards stay\n"
        "  --dump <hex vaddr>   print the FEX IR of the function containing the address\n"
        "  --scan               list function count and range statistics only\n"
        "  --funcs <file>       compare the FDE list with a 'start end' hex list (ehscan.py output)\n"
        "  --out <dir>          census output directory (default out/recomp)\n"
        "  --jobs <n>           worker threads (default: cores - 2, at most 22; fewer when the memory budget needs it)\n"
        "  --limit <n>, --every <n>   census (and compile) only the first n functions / every nth function\n"
#ifdef __APPLE__
        "  --base <hex>         host address of image vaddr 0 (default 0x3a7700000000 on macOS, which reserves everything below 0x7000000000:\n"
        "                       no plain constant of the game falls in it, the library is the same as with 0x2b00000000)\n"
#else
        "  --base <hex>         host address of image vaddr 0 (default 0x2b00000000: no plain constant of the game falls in it;\n"
        "                       a multiple of 4 GB below 0x8000000000, so that it also fits a 39-bit address space; others are tried when it cannot be mapped)\n"
#endif
        "  --host <profile>     target features: armv8.2 | armv8.4 (default) | armv9; armv9, or any profile with +rcpc-immo appended\n"
        "                       (armv8.4+rcpc-immo), lets ordered accesses use ldapur/stlur. Never for the Galaxy S10: they are undefined there.\n"
        "                       Not for the AYN Thor either: its fast core runs them up to three times slower\n"
        "  --no-multiblock      one basic block per unit (FEX default is multiblock; the game ships Multiblock=1)\n"
        "  --tso=<level>        x86 memory ordering on the ARM target, off | mono | full | paranoid (default full; off may hang a program that waits in a loop):\n"
        "                       mono: guest loads/stores are monotonic atomics (still ldr/str; the compiler may not hoist, forward or drop them);\n"
        "                       full: acquire loads and release stores (ldapr/stlr) except RSP-based operands, push and pop, a barrier around rep movs/stos;\n"
        "                       paranoid: full plus the stack, x87 and vector accesses (an oracle build, slow)\n"
        "  --tso-ranges <file>  per-function levels: lines `[miss] +<hex>[-+<hex>] [off|mono|full|paranoid]` (no word: full; '#' comments). An address names\n"
        "                       the function holding it, a range the functions starting in it; the last matching line wins\n"
        "  --vector-order=off|unit|all   --tso=full: barriers that keep 16-byte vector accesses in order with the others: inside each unit (the default),\n"
        "                       across calls and returns too (all: slower), or none\n"
        "  --no-float-runs      --tso=full: every float load is an ordered one, also in long runs of them, which are otherwise loaded plainly with one\n"
        "                       barrier after the run\n"
        "  --tso-unaligned=check|trap   an ordered 2/4/8-byte access tests its address and takes a plain access with a barrier when unaligned (check, the\n"
        "                       default), or is emitted without the test (trap: the runtime must emulate the faulting instruction; nothing does yet)\n"
        "  --lock-dmb           a full barrier after every lock-prefixed operation (diagnostic)\n"
        "  --no-gap-units       do not lift code the entry unit does not reach as extra units\n"
        "  --no-switch-tables   do not resolve jump tables (indirect jmps go through the dispatcher)\n"
        "  --no-discovery       skip the search for code without an FDE (data pointers, branch targets outside every function)\n"
        "  --no-secondary       no extra units for C++ landing pads and setjmp return sites\n"
        "  --extra-entries <file>  addresses that must be unit entries: the runtime's misses log (aot-misses.log, `miss +0x...` lines) or one hex address per line\n"
        "  --validate           run FEX's IR validation pass on every unit\n"
        "  --no-passes          skip the x87 and dead-flag passes\n"
        "  --no-size-hist       skip ir_ops_by_size.csv\n"
        "  --inject-crash <hex>, --inject-assert <hex>   test hooks: fault / FEX assert while lifting that function\n"
        "  --no-nice            do not lower the process priority to 19\n"
        "LLVM modes (need -DBB_RECOMP_LLVM=ON):\n"
        "  --emit-ll <hex vaddr|all> <file>   LLVM IR text (one function, or --limit N / all functions)\n"
        "  --obj <file>         compile to object files (<file> for 1 shard, else <base>.NNN.o + <base>.table.o)\n"
        "  --so <file>          compile and link a shared object: Android ARM64 (NDK ld.lld) or, with --target x86_64, a PC one (clang + lld)\n"
        "  --target aarch64|x86_64   (default aarch64)     -O0 | -O1 (default) | -O2\n"
        "  --shards <n>         modules compiled in parallel (default 64 or more: the memory plan makes the shards smaller, then the\n"
        "                       worker count lower, until the peak fits in 60% of the available RAM; 1 for --emit-ll)\n"
        "  --plan-only          print the memory plan (jobs, shards, estimated peak) and stop\n"
        "  --mem-fraction <f>   share of the available memory the compile may use (default 0.6)\n"
        "  --granular off|jumps|all   granular entries: units enterable at every instruction boundary (default jumps: the functions with table-like indirect\n"
        "                       jumps the lifter could not resolve for sure; all: every function, a size and compile time experiment)\n"
        "  --granular-funcs <file>   more granular functions: the functions holding the addresses in the file (a misses log works too)\n"
        "  --dump-units <file>  write the unit table (entry, end, extra, function, granular) as text, then go on\n"
        "  --check-entries <hex,hex,...>   image offsets that must be a unit entry or a granular entry; prints each, exit status 3 when one is not\n"
        "  --units-only         stop once the unit set is known (with --dump-units / --check-entries): no code is generated\n"
        "  --verify-llvm        run the LLVM verifier on every module\n"
        "  --flags-at-calls     also store NZCV before calls and returns (x86 flags are dead there; off by default)\n"
        "  --no-dirty-check     no `if (bbr_dirty[unit]) bbr_dirty_entry()` at the start of every unit (default: on)\n"
        "  --resume-entries     every call-return block is also an entry of its unit (resume flag in the guest state)\n"
        "  --variants <file|dir>   a variant catalog (variants/*.txt; repeatable): patch groups compiled as variants, native hook sites\n"
        "  --variant-report     list every variant and hook site in the summary\n"
        "  --print-catalog-hash print the hash of the --variants catalogs (16 hex digits; libbbaot.json catalog_hash) and stop\n"
        "  --manifest <file>    build manifest of an earlier build of this image (needs --resume): kept shards must match its object hashes, the library is checked against it\n"
        "  --manifest-out <file>  write the manifest of this build (needs --resume): shard keys, object and library SHA-256\n"
        "  --no-callee-saved    reload rbx, rbp, r12-r15 after calls too (default: the SysV callee-saved set is trusted)\n"
        "  --ndk <dir>          Android NDK for --so (release libraries)\n"
        "  --llvm-bin <dir>     clang and ld.lld from this directory instead of an NDK. libm.so stays a DT_NEEDED entry and the compiler builtins stay\n"
        "                       undefined: for tests on a computer, not for a library a phone loads\n"
        "  --runtime-soname <name>  the library that provides the bbr_* functions (default libmacadamia_cpu.so)\n"
        "  --bundle-dir <dir>   self-contained build: the bundle directory (default: <exe>/../share/bb-recomp, if present)\n"
        "  --helpers-dir <dir>  the x87 helper sources (default: helpers of the build)\n"
        "  --stats <file>       also write the compile summary here\n", stderr);
}

namespace {
using clk = std::chrono::steady_clock;
bool g_prog = false;  // --progress
std::mutex g_progMu;
std::string g_progStage;
uint64_t g_progLast = ~0ull;
clk::time_point g_progAt;

// BBR-PROGRESS lines (docs/NATIVE_CPU.md): the first of a stage, the last one (done >= total) and otherwise at most four a second, only when `done` grew.
void workHook(const char* stage, uint64_t done, uint64_t total) {
  std::lock_guard<std::mutex> g(g_progMu);
  const auto now = clk::now();
  const bool fresh = g_progStage != stage;
  if (!fresh && (done <= g_progLast || (done < total && now - g_progAt < std::chrono::milliseconds(250)))) return;   // (threads report out of order: never backwards)
  g_progStage = stage; g_progLast = done; g_progAt = now;
  printf("BBR-PROGRESS %s %" PRIu64 " %" PRIu64 "\n", stage, done, total);
  fflush(stdout);
}

// What --progress prints at the end of every run: BBR-ERROR (a failure that has a message), BBR-DONE <exit status>.
void progressEnd(int rc) {
  if (rc == 0) workHook("done", 1, 1);
  else if (rc != 128 + SIGTERM && rc != 128 + SIGINT) { std::string m = bbrLastError(); if (m.empty()) m = "failed (exit status " + std::to_string(rc) + ")"; for (char& c : m) if (c == '\n' || c == '\r') c = ' '; printf("BBR-ERROR %s\n", m.c_str()); }
  printf("BBR-DONE %d\n", rc);
  fflush(stdout);
}

[[noreturn]] void usageExit() {
  usage();
  if (g_prog) { bbrError("bad command line (bb-recomp --help)"); progressEnd(2); }
  exit(2);
}

// SIGTERM / SIGINT: the workers see the flag between two functions (and shards) and return; a watchdog ends the process when something does not (a long
// optimiser or code generator run, the linker) within a few seconds. Handlers that player mode installed stay.
void onStopSignal(int sig) { g_bbrStopSignal = sig; }
void installStopHandlers() {
  bool any = false;
  for (int sig : {SIGTERM, SIGINT}) {
    auto prev = signal(sig, onStopSignal);
    if (prev != SIG_DFL) signal(sig, prev); else any = true;
  }
  if (!any) return;
  std::thread([] {
    for (;;) {
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      const int sig = g_bbrStopSignal.load();
      if (!sig) continue;
      std::this_thread::sleep_for(std::chrono::seconds(8));
      if (g_prog) progressEnd(128 + sig);
      fflush(stdout);
      std::_Exit(128 + sig);
    }
  }).detach();
}
int stoppedStatus() { return 128 + g_bbrStopSignal.load(); }
} // namespace

static int recompRun(int argc, char** argv);

// The command line tool. With --progress it ends every run with BBR-DONE (see progressEnd).
int recompMain(int argc, char** argv) {
  for (int i = 1; i < argc; ++i) if (!strcmp(argv[i], "--progress")) g_prog = true;
  if (!g_prog) return recompRun(argc, argv);
  setvbuf(stdout, nullptr, _IOLBF, 0);
  g_progress.work = workHook;
  const int rc = recompRun(argc, argv);
  progressEnd(rc);
  return rc;
}

static int recompRun(int argc, char** argv) {
  std::string elf = "out/eboot.elf", funcsFile, dumpArg, bootFile, prxDir, extraFile;
  bool elfSet = false, baseSet = false, resume = false, cleanWork = false, printCatalogHash = false;
  uint64_t base = kDefaultLiftBase;  // see elf_image.h
  bool scanOnly = false, nice = true, dump = false, noSecondary = false, noDiscovery = false;
  CensusOptions co;
  co.lift.tso = TsoLevel::Full;  // x86 ordering unless a level is chosen (tests/recomp: `off` deadlocks and `mono` reads stale data in program beta)
  static TsoRanges tsoRanges;
  std::string tsoRangesFile;
  bool rcpcImmo = false, tsoAlignCheck = true, lockDmb = false, floatRuns = true; int vectorOrder = 1;
#ifdef BB_RECOMP_LLVM
  CompileOptions cc;
  bool shardsSet = false, jobsSet = false;
  cc.statsPath = "out/recomp/compile.txt";
  cc.bundleDir = bundleDirDefault();
#endif
  unsigned hw = std::thread::hardware_concurrency();
  co.jobs = std::min(22u, hw > 2 ? hw - 2 : 1u);
  for (int i = 1; i < argc; ++i) {
    auto is = [&](const char* s) { return !strcmp(argv[i], s); };
    auto arg = [&]() -> const char* { if (i + 1 >= argc) usageExit(); return argv[++i]; };
    if (is("--elf")) { elf = arg(); elfSet = true; }
    else if (is("--boot")) bootFile = arg();
    else if (is("--prx-dir")) prxDir = arg();
    else if (is("--progress")) {}   // handled by recompMain
    else if (is("--resume")) resume = true;
    else if (is("--clean-work")) cleanWork = true;
    else if (is("--dump")) { dump = true; dumpArg = arg(); }
    else if (is("--scan")) scanOnly = true;
    else if (is("--funcs")) funcsFile = arg();
    else if (is("--out")) co.outDir = arg();
    else if (is("--jobs")) { co.jobs = std::max(1, atoi(arg())); jobsSet = true; }
    else if (is("--limit")) co.limit = strtoull(arg(), nullptr, 0);
    else if (is("--every")) co.every = std::max<uint64_t>(1, strtoull(arg(), nullptr, 0));
    else if (is("--base")) { base = strtoull(arg(), nullptr, 16); baseSet = true; }
    else if (is("--host")) {
      co.lift.host = arg();
      const std::string sfx = "+rcpc-immo";
      if (co.lift.host.size() > sfx.size() && co.lift.host.compare(co.lift.host.size() - sfx.size(), sfx.size(), sfx) == 0) { co.lift.host.resize(co.lift.host.size() - sfx.size()); rcpcImmo = true; }
      if (co.lift.host == "armv9") rcpcImmo = true;
    }
    else if (is("--no-multiblock")) co.lift.multiblock = false;
    else if (is("--tso")) co.lift.tso = TsoLevel::Full;
    else if (!strncmp(argv[i], "--tso=", 6)) { if (!parseTsoLevel(argv[i] + 6, co.lift.tso)) usageExit(); }
    else if (is("--tso-ranges")) tsoRangesFile = arg();
    else if (is("--no-float-runs")) floatRuns = false;
    else if (is("--vector-order=off")) vectorOrder = 0;
    else if (is("--vector-order=unit")) vectorOrder = 1;
    else if (is("--vector-order=all")) vectorOrder = 2;
    else if (is("--tso-unaligned=check")) tsoAlignCheck = true;
    else if (is("--tso-unaligned=trap")) tsoAlignCheck = false;
    else if (is("--lock-dmb")) lockDmb = true;
    else if (is("--no-gap-units")) co.lift.gapUnits = false;
    else if (is("--no-switch-tables")) co.lift.switchTables = false;
    else if (is("--no-secondary")) noSecondary = true;
    else if (is("--no-discovery")) noDiscovery = true;
    else if (is("--extra-entries")) extraFile = arg();
    else if (is("--validate")) co.lift.validate = true;
    else if (is("--no-passes")) co.lift.passes = false;
    else if (is("--no-size-hist")) co.sizeHist = false;
    else if (is("--inject-crash")) co.lift.injectCrash = strtoll(arg(), nullptr, 16);
    else if (is("--inject-assert")) co.lift.injectAssert = strtoll(arg(), nullptr, 16);
    else if (is("--no-nice")) nice = false;
#ifdef BB_RECOMP_LLVM
    else if (is("--emit-ll")) { std::string a = arg(); cc.llPath = arg(); if (a == "all") cc.onlyVaddr = -1; else cc.onlyVaddr = strtoll(a.c_str(), nullptr, 16); }
    else if (is("--obj")) cc.objPath = arg();
    else if (is("--so")) cc.soPath = arg();
    else if (is("--target")) { std::string t = arg(); if (t == "aarch64") cc.target.aarch64 = true; else if (t == "x86_64") cc.target.aarch64 = false; else usageExit(); }
    else if (is("-O0")) cc.target.opt = 0;
    else if (is("-O1")) cc.target.opt = 1;
    else if (is("-O2")) cc.target.opt = 2;
    else if (is("--shards")) { cc.shards = std::max(1, atoi(arg())); shardsSet = true; }
    else if (is("--granular")) { std::string g = arg(); if (g == "off") cc.granular = CompileOptions::Granular::Off; else if (g == "jumps") cc.granular = CompileOptions::Granular::Jumps; else if (g == "all") cc.granular = CompileOptions::Granular::All; else usageExit(); }
    else if (is("--granular-funcs")) cc.granularList = arg();
    else if (is("--dump-units")) cc.unitsDump = arg();
    else if (is("--check-entries")) {
      std::string l = arg();
      for (size_t p = 0; p < l.size();) {
        char* e = nullptr; const char* c = l.c_str() + p;
        if (*c == '+') ++c;
        const uint64_t a = strtoull(c, &e, 16);
        if (e == c) break;
        cc.checkEntries.push_back(a);
        p = e - l.c_str(); while (p < l.size() && (l[p] == ',' || l[p] == ' ')) ++p;
      }
    }
    else if (is("--units-only")) cc.unitsOnly = true;
    else if (is("--verify-llvm")) cc.verify = true;
    else if (is("--plan-only")) cc.planOnly = true;
    else if (is("--mem-fraction")) cc.memFraction = std::max(0.05, atof(arg()));
    else if (is("--flags-at-calls")) cc.storeFlagsAtCalls = true;
    else if (is("--resume-entries")) cc.resumeEntries = true;
    else if (is("--no-dirty-check")) cc.dirtyCheck = false;
    else if (is("--no-callee-saved")) cc.calleeSaved = false;
    else if (is("--variants")) cc.variantPaths.push_back(arg());
    else if (is("--variant-report")) cc.variantReport = true;
    else if (is("--manifest")) cc.manifestIn = arg();
    else if (is("--manifest-out")) cc.manifestOut = arg();
    else if (is("--print-catalog-hash")) printCatalogHash = true;
    else if (is("--ndk")) cc.ndk = arg();
    else if (is("--llvm-bin")) cc.llvmBin = arg();
    else if (is("--runtime-soname")) cc.runtimeSoname = arg();
    else if (is("--bundle-dir")) cc.bundleDir = arg();
    else if (is("--helpers-dir")) cc.helpersDir = arg();
    else if (is("--stats")) cc.statsPath = arg();
    else if (is("--func")) cc.onlyVaddr = strtoll(arg(), nullptr, 16);
#endif
    else usageExit();
  }
#ifdef BB_RECOMP_LLVM
  if (printCatalogHash) {
    // The hash of the catalogs given with --variants (docs/COMPILER.md, "Catalog hash"): 16 hex digits.
    uint64_t h = 0; std::string e;
    if (!catalogHash(cc.variantPaths, h, e)) { bbrError("%s", e.c_str()); return 1; }
    printf("%016" PRIx64 "\n", h);
    return 0;
  }
#endif
  if (!tsoRangesFile.empty()) {
    std::string e;
    tsoRanges = TsoRanges();
    if (!tsoRanges.read(tsoRangesFile.c_str(), e)) { bbrError("--tso-ranges: %s", e.c_str()); return 1; }
    co.lift.tsoRanges = &tsoRanges;
    printf("memory ordering: default %s, %zu range lines from %s\n", tsoLevelName(co.lift.tso), tsoRanges.lines, tsoRangesFile.c_str());
  }
#ifdef BB_RECOMP_LLVM
  cc.target.rcpcImmo = rcpcImmo; cc.tsoAlignCheck = tsoAlignCheck; cc.lockDmb = lockDmb; cc.floatRuns = floatRuns; cc.vectorOrder = vectorOrder;
  if (!tsoRangesFile.empty()) cc.tsoRangesSha = bbrSha256OfFile(tsoRangesFile);
#else
  (void)rcpcImmo; (void)tsoAlignCheck; (void)lockDmb; (void)floatRuns; (void)vectorOrder;
#endif
  co.jobs = std::min(co.jobs, 22u); // 2 of 24 cores stay free on the dev PC
#ifndef _WIN32
  if (nice) setpriority(PRIO_PROCESS, 0, 19);
#endif
  installStopHandlers();
  ElfImage img; std::string err;
  {
    // The default base is tried first; when its address range cannot be mapped (a different kernel layout), the fallbacks (see elf_image.h). A base given with --base is the only one.
    std::vector<uint64_t> bases {base};
    if (!baseSet) for (uint64_t b : kFallbackLiftBases) bases.push_back(b);
    if (!baseSet) {
      // No plain constant of this program may look like an image address: take the first base its code has none for (elf_image.h).
      std::string e;
      const std::vector<uint64_t> safe = safeLiftBases(bootFile.empty() ? elf : bootFile, bases, e);
      if (!e.empty()) { bbrError("%s", e.c_str()); return 1; }
      if (safe.empty()) { bbrError("every default lift base has constants of this program in its window: choose one with --base"); return 1; }
      if (safe[0] != bases[0]) printf("lift base %#" PRIx64 " skipped: the program has a constant in its window\n", bases[0]);
      bases = safe;
    }
    for (size_t bi = 0; bi < bases.size(); ++bi) {
      img = ElfImage(); err.clear();
      const bool ok = bootFile.empty() ? img.load(elf, bases[bi], err) : img.loadBoot(bootFile, elf, prxDir, bases[bi], err);
      if (ok) break;
      if (!img.mapFailed || bi + 1 == bases.size()) { bbrError("%s%s", err.c_str(), bi ? " (the other lift bases were tried too)" : ""); return 1; }
      fprintf(stderr, "bb-recomp: %s; trying the lift base %#llx\n", err.c_str(), (unsigned long long)bases[bi + 1]);
    }
  }
  if (bbrStopRequested()) return stoppedStatus();
  std::vector<Func> funcs;
  bbrWork("scan", 0, 1);
  if (!scanAllFdes(img, funcs, err)) { bbrError("%s", err.c_str()); return 1; }
  uint64_t bytes = 0, mn = ~0ull, mx = 0; for (auto& f : funcs) { bytes += f.end - f.start; mn = std::min(mn, f.start); mx = std::max(mx, f.end); }
  if (img.boot) {
    printf("boot image %s: %zu modules\n", bootFile.c_str(), img.modules.size());
    for (auto& m : img.modules) {
      size_t n = 0; uint64_t b = 0;
      for (auto& f : funcs) if (f.start >= m.base && f.start < m.base + m.size) { ++n; b += f.end - f.start; }
      printf("  %-16s image +%#" PRIx64 " size %#" PRIx64 ": %zu FDE functions, %.2f MB\n", m.name.c_str(), m.base, m.size, n, b / 1e6);
    }
  }
  printf("image %s: text vaddr %#" PRIx64 "-%#" PRIx64 " mapped at base %#" PRIx64 "; %zu FDE functions, %.1f MB, range %#" PRIx64 "-%#" PRIx64 "\n",
         elf.c_str(), img.textLo, img.textHi, img.base, funcs.size(), bytes / 1e6, mn, mx);
  if (!funcsFile.empty()) {
    FILE* f = fopen(funcsFile.c_str(), "r"); if (!f) { bbrError("%s: %s", funcsFile.c_str(), strerror(errno)); return 1; }
    unsigned long long s, e; size_t n = 0, bad = 0;
    while (fscanf(f, "%llx %llx", &s, &e) == 2) { if (n >= funcs.size() || funcs[n].start != s || funcs[n].end != e) ++bad; ++n; }
    fclose(f);
    printf("compared with %s: %zu entries, %zu differ%s\n", funcsFile.c_str(), n, bad, n != funcs.size() ? " (count differs)" : "");
    if (bad || n != funcs.size()) return 1;
  }
  {
    const size_t nFde = funcs.size();
    const NonFde nf = addNonFdeEntries(img, funcs);
    if (nf.entries || nf.stubs) printf("non-FDE code the runtime enters: %zu start entries (eboot entry, module starts), %zu PLT stubs (%zu pseudo-functions added to the %zu FDE functions)\n", nf.entries, nf.stubs, funcs.size() - nFde, nFde);
  }
  static std::map<uint64_t, std::vector<uint64_t>> entryUnits;
  static EhScan eh;
  static ReturnsTwice rt;
  if (!noSecondary && !scanOnly) {
    scanLandingPads(img, funcs, eh);
    rt = findReturnsTwice(img);
    printf("secondary entries: %" PRIu64 " FDEs, %" PRIu64 " with an LSDA, %" PRIu64 " call-site records, %" PRIu64 " landing pads in %zu functions%s%s\n", eh.fdes, eh.fdesWithLsda, eh.callSites, eh.pads, eh.landingPads.size(),
           eh.badLsda ? " (unparsable: " : "", eh.badLsda ? (std::to_string(eh.badLsda) + " " + eh.firstError + ")").c_str() : "");
    if (img.boot) {
      printf("  returns-twice: %zu import(s) %s, %zu call targets (exports and PLT stubs), %zu GOT slots\n", rt.names.size(), rt.names.empty() ? "" : rt.names[0].c_str(), rt.targets.size(), rt.gotSlots.size());
    } else printf("  returns-twice: not looked for (plain eboot.elf has no import information; use --boot)\n");
    co.lift.landingPads = &eh.landingPads;
    if (!rt.targets.empty() || !rt.gotSlots.empty()) { co.lift.retTwiceTargets = &rt.targets; co.lift.retTwiceSlots = &rt.gotSlots; }
  }
  co.lift.entryUnits = &entryUnits;
  std::vector<uint64_t> extraEntries;
  if (!extraFile.empty()) {
    extraEntries = readEntryList(extraFile.c_str(), err);
    if (!err.empty()) { bbrError("%s", err.c_str()); return 1; }
    printf("extra entries: %zu addresses from %s\n", extraEntries.size(), extraFile.c_str());
    if (noDiscovery) { bbrError("--extra-entries needs the discovery (not --no-discovery)"); return 2; }
  }
  bbrWork("scan", 1, 1);
  if (bbrStopRequested()) return stoppedStatus();
  if (!noDiscovery && !scanOnly) {
    bbrWork("discover", 0, 1);
    const DiscoverResult d = discoverEntries(img, funcs, entryUnits, co.lift, co.jobs, extraEntries.empty() ? nullptr : &extraEntries);
    printf("discovery (%u rounds): %zu relocation pointers into code outside any FDE function (%zu did not decode), %zu more through rip-relative lea, %zu through branches: %zu functions added (%.2f MB), %zu call/jmp targets inside functions that no unit started at\n",
           d.rounds, d.relocCandidates, d.relocRejected, d.leaCandidates, d.branchCandidates, d.pseudoFuncs, d.pseudoBytes / 1e6, d.midEntries);
    if (!extraEntries.empty())
      printf("  extra entries: %zu addresses: %zu already function starts, %zu in the middle of functions (units), %zu new pseudo-functions, %zu rejected (outside the image or not code)\n",
             d.extraGiven, d.extraFuncStarts, d.extraMid, d.extraNew, d.extraRejected);
    if (bbrStopRequested()) return stoppedStatus();
  }
  if (scanOnly) return 0;
  if (dump) return dumpFunction(img, funcs, strtoull(dumpArg.c_str(), nullptr, 16), co.lift);
#ifdef BB_RECOMP_LLVM
  if (!cc.llPath.empty() || !cc.objPath.empty() || !cc.soPath.empty() || cc.planOnly || cc.unitsOnly || !cc.unitsDump.empty() || !cc.checkEntries.empty()) {
    cc.lift = co.lift; cc.jobs = co.jobs; cc.limit = co.limit; cc.every = co.every; cc.jobsFixed = jobsSet; cc.shardsFixed = shardsSet;
    if (!shardsSet && !cc.llPath.empty() && cc.objPath.empty() && cc.soPath.empty()) cc.shards = 1;
    cc.resume = resume;
    int rc = runCompile(img, funcs, cc);
    if (rc == 0 && cleanWork) for (const std::string& f : cc.workFiles) std::remove(f.c_str());
    return rc;
  }
#endif
  return runCensus(img, funcs, co);
}

int main(int argc, char** argv) {
#ifdef BBR_TOOL_VERSION
  if (argc == 2 && (!strcmp(argv[1], "--version") || !strcmp(argv[1], "-V"))) {
    printf("Macadamia recompiler %s\n"
           "A modified version of the Bloodborne Android Rebuild Tool 1.3.0 by ducvd89\n"
           "(https://github.com/ducvd89/Bloodborne-android-rebuild-tool), not an official release of it.\n"
           "Licence: GPL-3.0-or-later with the additional terms in ADDITIONAL_TERMS.md\n", BBR_TOOL_VERSION);
    return 0;
  }
#endif
  return recompMain(argc, argv);
}
