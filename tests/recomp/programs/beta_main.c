// SPDX-License-Identifier: GPL-3.0-or-later
// Program "beta": an executable and two modules with names of their own. Calls, data and callbacks across images, setjmp/longjmp,
// stack switches (fibers), a vtable, threads.
#include "guest.h"

extern u64 kit_hash(const void* p, u64 n);
extern u64 kit_fold(u64 (*fn)(u64), u64 n);       // calls the pointer it is given
extern const u32 kit_table[16];                   // data in a module
extern double shapes_total(u64 n);
extern u64 shapes_chain(u64 x);                   // shapes calls kit
typedef struct { u64 reg[8]; } JumpBuffer;
extern int kit_setjmp(JumpBuffer*) __attribute__((returns_twice));
extern void kit_longjmp(JumpBuffer*, int) __attribute__((noreturn));
extern void kit_switch(u64* saveSp, u64 newSp);   // stores the callee-saved registers, changes the stack, returns there

NOINLINE static u64 square(u64 x) { return x * x + 1; }
NOINLINE static u64 calls_kit(u64 x) { return kit_fold(square, x & 15) ^ x; }

static JumpBuffer jump;
NOINLINE static void deep(u64 n, volatile u64* trail) { *trail = mix(*trail, n); if (!n) kit_longjmp(&jump, 42); deep(n - 1, trail); *trail = 0; }
NOINLINE static u64 jumps(void) {
  volatile u64 trail = 1; volatile int rounds = 0;
  const int r = kit_setjmp(&jump);
  trail = mix(trail, r);
  if (++rounds < 5) deep(rounds * 3, &trail);
  return mix(trail, rounds);
}

static u64 mainSp, fiberSp[2], fiberLog = 11;
static unsigned char fiberStack[2][16384] __attribute__((aligned(16)));
static int fiberNow, fiberDone;
NOINLINE static void yield(void) { kit_switch(&fiberSp[fiberNow], mainSp); }
NOINLINE static u64 fiber_step(u64 id, u64 i) { yield(); return mix(id, i); }
static void fiber_body(void) {
  const u64 id = fiberNow; u64 local = id * 1000;
  for (u64 i = 0; i < 6 + id; ++i) { local += fiber_step(id, i); fiberLog = mix(fiberLog, local); }
  fiberDone |= 1 << id;
  for (;;) yield();
}
NOINLINE static u64 fibers(void) {
  for (int f = 0; f < 2; ++f) {
    u64* sp = (u64*)(fiberStack[f] + sizeof fiberStack[f]);
    *--sp = 0; *--sp = (u64)fiber_body; for (int i = 0; i < 6; ++i) *--sp = 0;   // as kit_switch leaves a stack
    fiberSp[f] = (u64)sp;
  }
  u64 turns = 0;
  while (fiberDone != 3) { fiberNow = turns++ & 1; kit_switch(&mainSp, fiberSp[fiberNow]); }
  return mix(fiberLog, turns);
}

typedef struct Shape Shape;
typedef struct { u64 (*area)(const Shape*); u64 (*scale)(Shape*, u64); } Vtable;
struct Shape { const Vtable* v; u64 w, h; };
static u64 rect_area(const Shape* s) { return s->w * s->h; }
static u64 tri_area(const Shape* s) { return s->w * s->h / 2; }
static u64 any_scale(Shape* s, u64 k) { s->w *= k; return s->v->area(s); }
static const Vtable rect = {rect_area, any_scale}, tri = {tri_area, any_scale};
static Shape shapes[4] = {{&rect, 3, 4}, {&tri, 5, 6}, {&rect, 7, 8}, {&tri, 9, 10}};
NOINLINE static u64 virtuals(void) { u64 h = 12; for (int r = 0; r < 50; ++r) for (int i = 0; i < 4; ++i) h = mix(h, shapes[i].v->scale(&shapes[i], 1 + (h & 3))); return h; }

static u64 counter, slots[4];
static u32 lock;
static u64 guarded;
static void worker(u64 id) {
  u64 h = id;
  for (int i = 0; i < 20000; ++i) {
    __atomic_fetch_add(&counter, id + 1, __ATOMIC_SEQ_CST);
    if (i % 16 == 0) {
      while (__atomic_exchange_n(&lock, 1, __ATOMIC_ACQUIRE)) while (__atomic_load_n(&lock, __ATOMIC_RELAXED)) __builtin_ia32_pause();
      guarded += id + 1; __atomic_store_n(&lock, 0, __ATOMIC_SEQ_CST);
    }
    h = mix(h, i);
  }
  slots[id] = h;
}

// Message passing with plain moves. x86 keeps the order of a thread's stores and of its loads, so a reader that sees the flag sees the data.
// ARM64 does not: a build without memory ordering may count stale reads here.
#define CELLS 64
static struct { volatile u64 data; char pad0[120]; volatile u64 flag; char pad1[120]; } cells[CELLS] __attribute__((aligned(128)));
static volatile u64 readerAt; static u64 stale;
static void messages(u64 id) {
  enum { ROUNDS = 400000 };
  if (id == 0) {
    for (u64 i = 1; i <= ROUNDS; ++i) {
      while (i > readerAt + CELLS / 2) __builtin_ia32_pause();
      cells[i * 7 % CELLS].data = i; cells[i * 7 % CELLS].flag = i;
    }
  } else {
    u64 bad = 0;
    for (u64 i = 1; i <= ROUNDS; ++i) {
      while (cells[i * 7 % CELLS].flag < i) {}
      bad += cells[i * 7 % CELLS].data != i; readerAt = i;
    }
    stale = bad;
  }
}

// A sequence lock around 32 floats: odd while they are being written. A reader that sees the same even number before and after its reads has a
// whole snapshot, if the float loads stay between the two loads of the number. The recompiler loads such long runs of floats plainly, with one
// barrier behind them: this is the test of that barrier.
// The writer rests between two snapshots. Under qemu, which computes floats in software, the reader needs longer rests to get a snapshot at all (run.py).
#ifndef QUIET
#define QUIET 1
#endif
#define REST(i) for (u64 w = (32 + ((i) & 127)) * QUIET; w; --w) __builtin_ia32_pause()
static struct { volatile u64 seq; char pad0[120]; volatile float f[32]; } lockbox __attribute__((aligned(128)));
static volatile u64 boxDone; static u64 torn;
#define F1(k) { const float e_ = lockbox.f[k] - want; d += e_ * e_; }
#define F4(k) F1(k) F1(k + 1) F1(k + 2) F1(k + 3)
#define F16(k) F4(k) F4(k + 4) F4(k + 8) F4(k + 12)
static void snapshots(u64 id) {
  if (id == 0) {
    for (u64 i = 1; !boxDone; i = i % 8000000 + 1) {   // (a float holds these exactly)
      lockbox.seq = 2 * i - 1; for (int k = 31; k >= 0; --k) lockbox.f[k] = (float)i;
      lockbox.seq = 2 * i; REST(i);
    }
  } else {
    u64 bad = 0, taken = 0;
    while (taken < 300000) {
      const u64 s = lockbox.seq; const float want = (float)(s >> 1); float d = 0;
      F16(0) F16(16)
      if (lockbox.seq != s || s & 1) continue;
      ++taken; bad += d != 0;
    }
    torn = bad; boxDone = 1;
  }
}

// The same with 16-byte vectors, which the recompiler loads and stores plainly: here the writer needs a barrier too (its first vector store must stay
// behind the odd number).
typedef u32 V4 __attribute__((vector_size(16)));
static struct { volatile u64 seq; char pad0[120]; volatile V4 v[8]; char pad1[128]; } vectorBox __attribute__((aligned(128)));
static volatile u64 vectorDone; static u64 vectorTorn;
#define V1(k) { d |= vectorBox.v[k] ^ want; }
static void vector_snapshots(u64 id) {
  if (id == 0) {
    for (u32 i = 1; !vectorDone; ++i) {
      const V4 x = {i, i, i, i}; const u64 even = (u64)i << 1;
      vectorBox.seq = even - 1; vectorBox.v[7] = x; vectorBox.v[6] = x; vectorBox.v[5] = x; vectorBox.v[4] = x; vectorBox.v[3] = x; vectorBox.v[2] = x; vectorBox.v[1] = x; vectorBox.v[0] = x;
      vectorBox.seq = even; REST(i);
    }
  } else {
    u64 bad = 0, taken = 0;
    while (taken < 300000) {
      const u64 s = vectorBox.seq; const u32 n = (u32)(s >> 1); const V4 want = {n, n, n, n}; V4 d = {0, 0, 0, 0};
      V1(0) V1(1) V1(2) V1(3) V1(4) V1(5) V1(6) V1(7)
      if (vectorBox.seq != s || s & 1) continue;
      ++taken; bad += (d[0] | d[1] | d[2] | d[3]) != 0;
    }
    vectorTorn = bad; vectorDone = 1;
  }
}

EXPORT void _start(void) {
  static const char words[] = "macadamia: a tough nut to crack";
  host_report("module_call", kit_hash(words, sizeof words)); host_report("module_callback", calls_kit(1234567));
  u64 h = 13; for (int i = 0; i < 16; ++i) h = mix(h, kit_table[i]);
  host_report("module_data", h); host_report("module_double", bits(shapes_total(40))); host_report("module_chain", shapes_chain(99));
  host_report("host_callback", host_callback(calls_kit, 7)); host_report("setjmp", jumps()); host_report("fibers", fibers()); host_report("virtuals", virtuals());
  host_threads(worker, 4);
  host_report("threads_counter", counter); host_report("threads_guarded", guarded); host_report_mem("threads_slots", slots, sizeof slots);
  host_threads(messages, 2); host_report("order_stale_reads", stale);
  host_threads(snapshots, 2); host_report("order_torn_reads", torn);
  host_threads(vector_snapshots, 2); host_report("order_torn_vectors", vectorTorn);
}
