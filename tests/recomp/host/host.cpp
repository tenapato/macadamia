// SPDX-License-Identifier: GPL-3.0-or-later
// Runs a synthetic PS4 program and prints what it reports, one line per value.
//
//   host-x86_64 <image>          the original x86-64 code (the CPU, or Rosetta, executes it): the reference
//   host-arm64 <image> <lib.so>  the library macadamia-recomp made from the image. It is the Android ARM64 file itself: macOS and glibc cannot
//                                dlopen it, so a small ELF loader maps it. On x86-64 Linux qemu runs this program. The interface is compiler/docs/RECOMP_ABI.md.
//   host-android <image> <lib.so>  the same on a phone, where Android's own dlopen loads the library. This source is then libmacadamia_cpu.so,
//                                the runtime library the recompiled one asks for (launcher.cpp is the program).
//
// The same source builds them all, so the host functions and the image loader cannot differ between them.
#include <algorithm>
#include <atomic>
#include <cinttypes>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <cstdarg>
#include <ctime>
#include <sys/mman.h>
#if defined(__APPLE__)
#include <mach/mach.h>
#include <mach/mach_vm.h>
#endif
#if !defined(__ANDROID__)
#define HELPER static
#else
#include <dlfcn.h>
#define HELPER __attribute__((visibility("default")))   // (the recompiled library finds the bbr_* functions by name)
#endif

[[noreturn]] static void die(const char* format, ...) {
  va_list a; va_start(a, format); fputs("host: ", stderr); vfprintf(stderr, format, a); fputc('\n', stderr); va_end(a); fflush(stdout); _Exit(3);
}
static std::vector<uint8_t> readFile(const char* path) {
  FILE* f = fopen(path, "rb"); if (!f) die("cannot open %s", path);
  std::vector<uint8_t> d; uint8_t b[65536]; size_t n;
  while ((n = fread(b, 1, sizeof b, f)) > 0) d.insert(d.end(), b, b + n);
  fclose(f); return d;
}
constexpr uint64_t Page = 0x4000;
static uint64_t pageUp(uint64_t v) { return (v + Page - 1) & ~(Page - 1); }

// ------------------------------------------------------------------------------------------------ the image ----
static uint64_t g_base, g_size, g_entry;
static uint64_t callGuest(uint64_t fn, uint64_t arg);

static std::mutex g_out;
extern "C" {
static void host_report(const char* name, uint64_t v) { std::lock_guard<std::mutex> l(g_out); printf("%s %016" PRIx64 "\n", name, v); }
static void host_report_mem(const char* name, const uint8_t* p, uint64_t n) {
  uint64_t h = 0xcbf29ce484222325ull; for (uint64_t i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001b3ull;
  host_report(name, h);
}
static uint64_t host_mix(uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f) { return a + 3 * b + 5 * c + 7 * d + 11 * e + 13 * f; }
static double host_scale(double a, double b) { return a * b + 0.25; }
static uint64_t host_callback(uint64_t fn, uint64_t arg) { return callGuest(fn, arg) + 1; }
static uint64_t host_clock(void) { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000000ull + t.tv_nsec; }
static void host_threads(uint64_t fn, uint64_t count) {
  std::vector<std::thread> t; for (uint64_t i = 0; i < count; ++i) t.emplace_back([=] { callGuest(fn, i); });
  for (auto& x : t) x.join();
}
}
struct HostFunction { const char* name; void* fn; bool floats; };
static const HostFunction kHost[] = {
  {"host_report", (void*)host_report, false}, {"host_report_mem", (void*)host_report_mem, false}, {"host_mix", (void*)host_mix, false},
  {"host_scale", (void*)host_scale, true}, {"host_callback", (void*)host_callback, false}, {"host_threads", (void*)host_threads, false},
  {"host_clock", (void*)host_clock, false},
};
static uint64_t hostAddress(size_t index);   // what guest code sees as the function's address

static void loadImage(const char* path) {
  const std::vector<uint8_t> f = readFile(path);
  size_t pos = 8;
  auto u64 = [&] { uint64_t v; if (pos + 8 > f.size()) die("%s: truncated", path); memcpy(&v, f.data() + pos, 8); pos += 8; return v; };
  if (f.size() < 8 || memcmp(f.data(), "BBPROBE5", 8)) die("%s: not an image", path);
  g_size = u64(); g_entry = u64();
  const uint64_t ns = u64(), nr = u64(), ni = u64(); pos += 6 * 8;
  const uint64_t nm = u64(); pos += nm * 56;
  std::map<uint64_t, uint64_t> bound; for (uint64_t n = u64(); n; --n) { const uint64_t i = u64(), a = u64(); u64(); bound[i] = a; }
  struct Segment { uint64_t at, size, flags; }; std::vector<Segment> segments; for (uint64_t i = 0; i < ns; ++i) { const uint64_t a = u64(), s = u64(), fl = u64(); segments.push_back({a, s, fl}); }
  std::vector<std::string> names; for (uint64_t i = 0; i < ni; ++i) { names.push_back((const char*)f.data() + pos); pos += 128; }
#if defined(__APPLE__)   // one address for both programs, so that pointers stored in guest memory are equal too
  mach_vm_address_t at = 0x5a0000000000ull;
  if (mach_vm_allocate(mach_task_self(), &at, pageUp(g_size), VM_FLAGS_FIXED) != KERN_SUCCESS) die("cannot map the image");
  g_base = at;
#else                    // a phone's address space may end at 0x8000000000
  void* const want = (void*)0x1a00000000ull;
  if (mmap(want, pageUp(g_size), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) != want) die("cannot map the image");
  g_base = (uint64_t)want;
#endif
  memcpy((void*)g_base, f.data() + pos + nr * 32, g_size);
  for (uint64_t i = 0; i < nr; ++i) {
    const uint64_t target = u64(), kind = u64(), value = u64(), addend = u64();
    uint64_t v = g_base + value;
    if (kind) {
      if (bound.count(value)) v = g_base + bound[value] + addend;
      else {
        size_t h = 0; while (h < std::size(kHost) && names[value] != kHost[h].name) ++h;
        if (h == std::size(kHost)) die("import %s has no provider", names[value].c_str());
        v = hostAddress(h);
      }
    }
    memcpy((void*)(g_base + target), &v, 8);
  }
#if defined(__x86_64__)
  for (auto& s : segments)
    if (s.flags & 1 && mprotect((void*)(g_base + (s.at & ~(Page - 1))), pageUp(s.at + s.size) - (s.at & ~(Page - 1)), PROT_READ | PROT_EXEC)) die("mprotect");
#endif   // (the ARM64 host never executes the image: it stays plain data)
}

#if defined(__x86_64__)
// ------------------------------------------------------------------------------------------------ x86-64: run it ----
static uint64_t hostAddress(size_t index) { return (uint64_t)kHost[index].fn; }
static uint64_t callGuest(uint64_t fn, uint64_t arg) { return ((uint64_t (*)(uint64_t))fn)(arg); }
static void loadLibrary(const char*) { die("the x86-64 host runs the image itself"); }
static constexpr bool kNeedsLibrary = false;
#else
// ------------------------------------------------------------------------------------------------ ARM64: recompiled units ----
// The register file the units work on (FEX's CPUState, compiler/docs/RECOMP_ABI.md "Guest state"). Only the named fields are used here.
struct alignas(64) GuestState {
  uint64_t reserved0[2]; uint32_t pf, af; uint64_t rip, regs[16]; uint64_t reserved1[3], resume; uint64_t ymmHigh[16][2], xmm[16][2]; uint8_t reserved2[256];
  uint16_t es, cs, ss, ds, gs, fs; uint32_t mxcsr; uint32_t cached[4]; uint64_t gsBase, fsBase; uint8_t flags[48]; uint64_t mm[8][2];
  uint64_t* segments[2]; uint16_t fcw; uint8_t ftw, reserved3[5]; uint64_t gdt[32];
};
static_assert(offsetof(GuestState, rip) == 24 && offsetof(GuestState, regs) == 32 && offsetof(GuestState, resume) == 184 && offsetof(GuestState, ymmHigh) == 192 &&
              offsetof(GuestState, xmm) == 448 && offsetof(GuestState, mxcsr) == 972 && offsetof(GuestState, gsBase) == 992 && offsetof(GuestState, flags) == 1008 &&
              offsetof(GuestState, mm) == 1056 && offsetof(GuestState, fcw) == 1200 && sizeof(GuestState) == 1472);
enum { RAX, RCX, RDX, RBX, RSP, RBP, RSI, RDI, R8, R9 };
using Unit = void (*)(GuestState*);
struct UnitEntry { uint64_t vaddr; Unit fn; };
struct FunctionEntry { uint32_t start, end, first, count; };

constexpr uint64_t kStubs = 0x7e0000000000ull;     // host functions: addresses that are only recognised, never read or run
constexpr uint64_t kReturn = kStubs + 0xffff0;     // the return address of a call from the host
static uint64_t hostAddress(size_t index) { return kStubs + index * 16; }
static const UnitEntry* g_units; static uint64_t g_unitCount;
static const FunctionEntry* g_funcs; static uint64_t g_funcCount; static const uint8_t* g_granular;
static bool g_resume;
static thread_local unsigned t_unwound;

static Unit findUnit(uint64_t rip) {
  const uint64_t v = rip - g_base; if (v >= g_size) return nullptr;
  uint64_t lo = 0, hi = g_unitCount; while (lo < hi) { const uint64_t m = (lo + hi) / 2; if (g_units[m].vaddr < v) lo = m + 1; else hi = m; }
  return lo < g_unitCount && g_units[lo].vaddr == v ? g_units[lo].fn : nullptr;
}
// Enters a function in its middle: at a return address (libraries with resume entries) or at any instruction (granular functions).
static bool enterMiddle(GuestState* s, uint64_t rip) {
  const uint64_t v = rip - g_base; if (v >= g_size) return false;
  uint64_t lo = 0, hi = g_funcCount; while (lo < hi) { const uint64_t m = (lo + hi) / 2; if (g_funcs[m].start <= v) lo = m + 1; else hi = m; }
  if (!lo || v >= g_funcs[lo - 1].end) return false;
  const FunctionEntry& f = g_funcs[lo - 1];
  if (!g_resume && !(g_granular && g_granular[lo - 1])) return false;
  for (uint32_t u = f.first; u < f.first + f.count; ++u) { s->rip = rip; s->resume = 1; g_units[u].fn(s); if (!s->resume) return true; }
  s->resume = 0; return false;
}
static void callHost(GuestState* s, const HostFunction& h) {
  uint64_t* r = s->regs;
  if (h.floats) {
    double a, b; memcpy(&a, s->xmm[0], 8); memcpy(&b, s->xmm[1], 8);
    const double v = ((double (*)(double, double))h.fn)(a, b); memcpy(s->xmm[0], &v, 8); s->xmm[0][1] = 0;
  } else r[RAX] = ((uint64_t (*)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t))h.fn)(r[RDI], r[RSI], r[RDX], r[RCX], r[R8], r[R9]);
  memcpy(&s->rip, (void*)r[RSP], 8); r[RSP] += 8;   // its `ret`
}
extern "C" {
HELPER void bbr_dispatch(GuestState* s, uint64_t target) {
  for (int hop = 0; hop < 8; ++hop) {
    s->rip = target;
    if (Unit u = findUnit(target)) return u(s);
    if (target - kStubs < std::size(kHost) * 16) return callHost(s, kHost[(target - kStubs) / 16]);
    const uint8_t* code = (const uint8_t*)target;
    if (target - g_base < g_size - 6 && code[0] == 0xff && code[1] == 0x25) {   // an import thunk: jmp [rip + disp]
      int32_t d; memcpy(&d, code + 2, 4); memcpy(&target, code + 6 + d, 8); continue;
    }
    if (enterMiddle(s, target)) return;
    break;
  }
  die("no recompiled code for image +%#" PRIx64 " (address %#" PRIx64 ")", target - g_base, target);
}
HELPER void bbr_dispatch_tail(GuestState* s) { bbr_dispatch(s, s->rip); }
// A callee returned somewhere else than to its caller: run on from there when code starts there, else let the callers return too.
HELPER void bbr_unwound(GuestState* s) {
  if (t_unwound >= 16 || s->rip == kReturn) return;
  ++t_unwound; if (Unit u = findUnit(s->rip)) u(s); else enterMiddle(s, s->rip); --t_unwound;
}
HELPER void bbr_dirty_entry(GuestState*, uint64_t v) { die("the unit at image +%#" PRIx64 " was not translated", v); }
HELPER void bbr_trap(GuestState* s, uint64_t kind) { die("trap %#" PRIx64 " at image +%#" PRIx64, kind, s->rip - g_base); }
HELPER void bbr_syscall(GuestState* s) { die("syscall at image +%#" PRIx64, s->rip - g_base); }
struct Pair { uint64_t lo, hi; };
HELPER Pair bbr_cpuid(GuestState*, uint64_t, uint64_t) { return {0, 0}; }
HELPER uint64_t bbr_rdtsc() { return __builtin_arm_rsr64("CNTVCT_EL0"); }
HELPER uint64_t bbr_xgetbv(uint64_t) { return 7; }
HELPER uint64_t bbr_processor_id() { return 0; }
// x86 rounding modes: 0 nearest, 1 down, 2 up, 3 toward zero. FPCR.RMode (bits 22-23): 0 nearest, 1 up, 2 down, 3 zero. Bit 24 flushes denormals.
static uint64_t rmode(uint64_t x86) { return (x86 & 1) << 1 | (x86 >> 1 & 1); }
HELPER void bbr_set_rounding(uint64_t mode, uint64_t, uint64_t) {
  uint64_t c = __builtin_arm_rsr64("FPCR"); c = (c & ~(7ull << 22)) | rmode(mode) << 22 | (mode >> 2 & 1) << 24; __builtin_arm_wsr64("FPCR", c);
}
HELPER uint64_t bbr_get_rounding() { return rmode(__builtin_arm_rsr64("FPCR") >> 22); }
HELPER uint64_t bbr_push_rounding(uint64_t mode) { const uint64_t c = __builtin_arm_rsr64("FPCR"); __builtin_arm_wsr64("FPCR", (c & ~(3ull << 22)) | rmode(mode) << 22); return c; }
HELPER void bbr_pop_rounding(uint64_t saved) { __builtin_arm_wsr64("FPCR", saved); }
#if !defined(__ANDROID__)
__int128 __divti3(__int128, __int128); unsigned __int128 __udivti3(unsigned __int128, unsigned __int128);
__int128 __modti3(__int128, __int128); unsigned __int128 __umodti3(unsigned __int128, unsigned __int128);
#endif
}
#if !defined(__ANDROID__)
#define F(name) {#name, (void*)name}
static const std::map<std::string, void*> kRuntime = {
  F(bbr_dispatch), F(bbr_dispatch_tail), F(bbr_unwound), F(bbr_dirty_entry), F(bbr_trap), F(bbr_syscall), F(bbr_cpuid), F(bbr_rdtsc), F(bbr_xgetbv), F(bbr_processor_id),
  F(bbr_set_rounding), F(bbr_get_rounding), F(bbr_push_rounding), F(bbr_pop_rounding), F(__divti3), F(__udivti3), F(__modti3), F(__umodti3), F(memcpy), F(memset), F(memmove),
  {"fmod", (void*)(double (*)(double, double))fmod}, {"remainder", (void*)(double (*)(double, double))remainder}, {"trunc", (void*)(double (*)(double))trunc},
  {"exp2", (void*)(double (*)(double))exp2}, {"log2", (void*)(double (*)(double))log2}, {"atan2", (void*)(double (*)(double, double))atan2},
  {"tan", (void*)(double (*)(double))tan}, {"sin", (void*)(double (*)(double))sin}, {"cos", (void*)(double (*)(double))cos},
};
#endif

static uint64_t callGuest(uint64_t fn, uint64_t arg) {
  constexpr size_t kStack = 1 << 20;   // (not from malloc: Android tags its pointers)
  auto* stack = (uint8_t*)mmap(nullptr, kStack, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0); if (stack == MAP_FAILED) die("mmap");
  GuestState s {};
  s.pf = 1; s.flags[1] = s.flags[9] = s.flags[10] = 1; s.flags[27] = 1 << 5; s.mxcsr = 0x1f80; s.fcw = 0x37f;
  s.segments[0] = s.segments[1] = s.gdt; s.cs = 6 << 3; s.gdt[6] = 0x002f00000000ffffull;   // a 64-bit code segment
  uint64_t sp = (uint64_t)stack + kStack; sp -= 8; memcpy((void*)sp, &kReturn, 8);
  s.regs[RSP] = sp; s.regs[RDI] = arg;
  bbr_dispatch(&s, fn);
  while (s.rip != kReturn) { const uint64_t rip = s.rip; if (Unit u = findUnit(rip)) u(&s); else if (!enterMiddle(&s, rip)) die("returned to image +%#" PRIx64 ", where no code can be entered", rip - g_base); }
  if (s.regs[RSP] != sp + 8) die("the guest stack is off by %lld bytes", (long long)(s.regs[RSP] - sp - 8));
  munmap(stack, kStack);
  return s.regs[RAX];
}

#if !defined(__ANDROID__)
struct Section { uint32_t name, type; uint64_t flags, addr, offset, size; uint32_t link, info; uint64_t align, entsize; };
struct Segment { uint32_t type, flags; uint64_t offset, vaddr, paddr, filesz, memsz, align; };
struct Symbol { uint32_t name; uint8_t info, other; uint16_t shndx; uint64_t value, size; };
struct Rela { uint64_t offset, info; int64_t addend; };
static std::map<std::string, uint8_t*> g_symbols;
static uint8_t* librarySymbol(const char* name) { auto it = g_symbols.find(name); return it == g_symbols.end() ? nullptr : it->second; }
static void openLibrary(const char* path) {
  const std::vector<uint8_t> f = readFile(path);
  auto at = [&](uint64_t o, uint64_t n) { if (o > f.size() || n > f.size() - o) die("%s: bad offset", path); return f.data() + o; };
  if (memcmp(at(0, 64), "\x7f" "ELF\2\1", 6) || *(const uint16_t*)at(18, 2) != 183) die("%s: not an ARM64 ELF file", path);
  uint64_t phoff, shoff; memcpy(&phoff, at(32, 8), 8); memcpy(&shoff, at(40, 8), 8);
  const uint16_t phnum = *(const uint16_t*)at(56, 2), shnum = *(const uint16_t*)at(60, 2);
  auto* ph = (const Segment*)at(phoff, phnum * sizeof(Segment)); auto* sh = (const Section*)at(shoff, shnum * sizeof(Section));
  uint64_t top = 0; for (int i = 0; i < phnum; ++i) if (ph[i].type == 1) top = std::max(top, pageUp(ph[i].vaddr + ph[i].memsz));
  auto* base = (uint8_t*)mmap(nullptr, top, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0); if (base == MAP_FAILED) die("mmap");
  for (int i = 0; i < phnum; ++i) if (ph[i].type == 1) memcpy(base + ph[i].vaddr, at(ph[i].offset, ph[i].filesz), ph[i].filesz);
  const Symbol* symbols = nullptr; const char* strings = nullptr; uint64_t count = 0;
  for (int i = 0; i < shnum; ++i) if (sh[i].type == 11) { symbols = (const Symbol*)at(sh[i].offset, sh[i].size); count = sh[i].size / sizeof(Symbol); strings = (const char*)at(sh[sh[i].link].offset, 1); }
  for (uint64_t i = 0; i < count; ++i) if (symbols[i].shndx) g_symbols[strings + symbols[i].name] = base + symbols[i].value;
  for (int i = 0; i < shnum; ++i) {
    if (sh[i].type != 4) continue;
    auto* r = (const Rela*)at(sh[i].offset, sh[i].size);
    for (uint64_t n = sh[i].size / sizeof(Rela); n; --n, ++r) {
      const uint32_t type = (uint32_t)r->info; uint64_t v = (uint64_t)base + r->addend;
      if (type == 257 || type == 1025 || type == 1026) {   // ABS64, GLOB_DAT, JUMP_SLOT
        const Symbol& s = symbols[r->info >> 32]; const char* name = strings + s.name;
        if (s.shndx) v = (uint64_t)base + s.value + r->addend;
        else { auto it = kRuntime.find(name); if (it == kRuntime.end()) die("%s needs %s, which the test host does not have", path, name); v = (uint64_t)it->second + r->addend; }
      } else if (type != 1027) die("%s: relocation type %u", path, type);
      memcpy(base + r->offset, &v, 8);
    }
  }
  for (int i = 0; i < phnum; ++i) if (ph[i].type == 1 && ph[i].flags & 1) {
    uint8_t* lo = base + (ph[i].vaddr & ~(Page - 1)); const size_t n = pageUp(ph[i].vaddr + ph[i].memsz) - (ph[i].vaddr & ~(Page - 1));
    if (mprotect(lo, n, PROT_READ | PROT_EXEC)) die("mprotect"); __builtin___clear_cache((char*)lo, (char*)lo + n);
  }
}
#else
static void* g_library;
static uint8_t* librarySymbol(const char* name) { return (uint8_t*)dlsym(g_library, name); }
static void openLibrary(const char* path) { g_library = dlopen(path, RTLD_NOW | RTLD_LOCAL); if (!g_library) die("%s", dlerror()); }
#endif
static constexpr bool kNeedsLibrary = true;
static void loadLibrary(const char* path) {
  openLibrary(path);
  auto need = [&](const char* name) { uint8_t* p = librarySymbol(name); if (!p) die("%s: no %s", path, name); return p; };
  if (*(uint32_t*)need("bbr_abi_version") != 2) die("%s: other ABI version", path);
  *(uint64_t*)need("bbr_image_base") = g_base;
  g_units = (const UnitEntry*)need("bbr_units"); g_unitCount = *(uint64_t*)need("bbr_unit_count");
  g_funcs = (const FunctionEntry*)need("bbr_funcs"); g_funcCount = *(uint64_t*)need("bbr_func_count");
  g_granular = librarySymbol("bbr_func_granular"); g_resume = *(uint64_t*)need("bbr_abi_flags") & 1;
}
#endif

#if !defined(__ANDROID__)
#define HOST_MAIN main
#else
#define HOST_MAIN macadamia_test_main
extern "C" __attribute__((visibility("default"))) int macadamia_test_main(int, char**);
#endif
int HOST_MAIN(int argc, char** argv) {
  if (argc != (kNeedsLibrary ? 3 : 2)) die("usage: host-x86_64 <image> | host-arm64 <image> <library.so>");
  loadImage(argv[1]);
  if (kNeedsLibrary) loadLibrary(argv[2]);
  callGuest(g_base + g_entry, 0);
  puts("done"); return 0;
}
