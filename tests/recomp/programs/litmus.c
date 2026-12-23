// SPDX-License-Identifier: GPL-3.0-or-later
// Program "litmus": what x86 promises about the order of memory accesses between threads, as small races run millions of times.
// Every test counts outcomes that x86 forbids, so an x86 CPU reports 0. What the name starts with says which build must report 0 too (litmus.py):
//   order_   every build with memory ordering      call_    --vector-order=all and --tso=paranoid       loose_   only --tso=paranoid
//   whole_   every build but --tso=paranoid, which reads and writes a vector in two halves
//   witness_ allowed on x86: it must be seen now and then, or the races were not close enough to show anything
#include "guest.h"
#include <immintrin.h>
#ifndef QUIET
#define QUIET 1
#endif

typedef u32 V4 __attribute__((vector_size(16)));
typedef u64 V2 __attribute__((vector_size(16)));
typedef union { volatile u64 q[16]; volatile u32 d[32]; volatile uint8_t b[128]; volatile float f[32]; volatile V4 v[8]; } Cell;   // two cache lines
enum { N = 128, ROUNDS = QUIET > 1 ? 100 : 12000 };
static Cell X[N] __attribute__((aligned(128))), Y[N] __attribute__((aligned(128))), Z[N] __attribute__((aligned(128)));
static uint8_t pages[(N + 1) * 4096] __attribute__((aligned(4096)));
static u64 r[4][N][2] __attribute__((aligned(128)));   // what each thread read
static struct { u64 v; char pad[120]; } gate __attribute__((aligned(128)));

// Each round writes its own number n, so nothing has to be reset: a value below n is an old one. Y is walked in another order than X, so that the two
// accesses of a thread hit and miss the cache independently of each other.
#define EACH for (u64 i = 0; i < N; ++i)
#define P(i) ((i) * 37 & (N - 1))
#define x X[i].q[0]
#define y Y[P(i)].q[0]
#define A r[id][i][0]
#define B r[id][i][1]
#define BODY(name) NOINLINE static void name(u64 n, u64 id)
#define UNUSED (void)n, (void)id
#define FULL(v) ((V4){(u32)(v), (u32)(v), (u32)(v), (u32)(v)})
#define LOW(vec) (((V2)(vec))[0] & 0xffffffff)

typedef struct { const char* name; u32 threads, scale; void (*run[4])(u64 n, u64 id); u64 (*bad)(u64 i, u64 n); } Test;

// ---------------- message passing: two stores, two loads the other way round
BODY(w_xy) { UNUSED; EACH { x = n; y = n; } }
BODY(r_yx) { UNUSED; EACH { A = y; B = x; } }
static u64 bad_mp(u64 i, u64 n) { return r[1][i][0] == n && r[1][i][1] != n; }
BODY(w_small) { UNUSED; EACH { X[i].d[1] = (u32)n; Y[P(i)].b[5] = (uint8_t)n; } }
BODY(r_small) { UNUSED; EACH { A = Y[P(i)].b[5]; B = X[i].d[1]; } }
static u64 bad_small(u64 i, u64 n) { return r[1][i][0] == (uint8_t)n && r[1][i][1] != n; }
BODY(w_float) { UNUSED; EACH { X[i].f[0] = (float)n; Y[P(i)].f[0] = (float)n; } }
BODY(r_float) { UNUSED; EACH { const float a = Y[P(i)].f[0], b = X[i].f[0]; A = (u64)a; B = (u64)b; } }
// the data crosses a cache line, or a page; the flag is not aligned but inside 8 aligned bytes, where every x86-64 CPU writes it in one piece
typedef u64 Any8 __attribute__((aligned(1)));
typedef u32 Any4 __attribute__((aligned(1)));
#define AT(p) (*(volatile Any8*)(p))
#define AT4(p) (*(volatile Any4*)(p))
BODY(w_line) { UNUSED; EACH { AT(X[i].b + 61) = n; y = n; } }
BODY(r_line) { UNUSED; EACH { A = y; B = AT(X[i].b + 61); } }
BODY(w_page) { UNUSED; EACH { AT(pages + 4096 * i + 4091) = n; y = n; } }
BODY(r_page) { UNUSED; EACH { A = y; B = AT(pages + 4096 * i + 4091); } }
BODY(w_odd) { UNUSED; EACH { x = n; AT4(Y[P(i)].b + 10) = (u32)n; } }
BODY(r_odd) { UNUSED; EACH { A = AT4(Y[P(i)].b + 10); B = x; } }
// locked operations as the flag, and one that fails
BODY(w_lock) { UNUSED; EACH { x = n; __atomic_fetch_add(&y, 1, __ATOMIC_SEQ_CST); } }
BODY(r_lock) { UNUSED; EACH { u64 v = 0; __asm__ volatile("lock xaddq %0, %1" : "+r"(v), "+m"(y) : : "cc"); A = v; B = x; } }
BODY(r_casfail) { UNUSED; EACH { u64 old = ~0ull; __asm__ volatile("lock cmpxchgq %2, %1" : "+a"(old), "+m"(y) : "r"(0ull) : "cc"); A = old; B = x; } }
// a block written by rep stos or rep movs, then the flag
BODY(w_rep) { UNUSED; EACH { void* d = (void*)X[i].q; u64 c = 16; __asm__ volatile("rep stosq" : "+D"(d), "+c"(c) : "a"(n) : "memory"); y = n; } }
BODY(r_rep) { UNUSED; EACH { A = y; u64 c = 16, got[16]; void *d = got, *s = (void*)X[i].q; __asm__ volatile("rep movsq" : "+D"(d), "+S"(s), "+c"(c) : : "memory"); B = got[i & 15]; } }

// ---------------- store buffering: x86 lets a load pass an earlier store, unless a full barrier or a locked operation stands between them
static u64 bad_sb(u64 i, u64 n) { return r[0][i][0] != n && r[1][i][0] != n; }
#define SB(name, first, between, second) \
  BODY(name##_0) { UNUSED; EACH { volatile u64 *p = first(0), *q = second(0); u64 v = n, t = 0; __asm__ volatile(between : "+r"(v), "+r"(t), "+m"(*p) : "m"(*q), "m"(Z[id * 8]), "x"(FULL(n)) : "rax", "cc", "memory"); A = v; } } \
  BODY(name##_1) { UNUSED; EACH { volatile u64 *p = first(1), *q = second(1); u64 v = n, t = 0; __asm__ volatile(between : "+r"(v), "+r"(t), "+m"(*p) : "m"(*q), "m"(Z[id * 8]), "x"(FULL(n)) : "rax", "cc", "memory"); A = v; } }
#define MINE(t) ((t) ? &y : &x)
#define OTHER(t) ((t) ? &x : &y)
SB(sb_plain, MINE, "movq %0, %2\n movq %3, %0", OTHER)
SB(sb_mfence, MINE, "movq %0, %2\n mfence\n movq %3, %0", OTHER)
SB(sb_xchg, MINE, "xchgq %0, %2\n movq %3, %0", OTHER)
SB(sb_xadd, MINE, "movq $1, %1\n lock xaddq %1, %2\n movq %3, %0", OTHER)   // (x counts the rounds by itself)
SB(sb_cmpxchg, MINE, "movq %2, %%rax\n lock cmpxchgq %0, %2\n movq %3, %0", OTHER)
SB(sb_lock_other, MINE, "movq %0, %2\n lock orq $0, %4\n movq %3, %0", OTHER)            // the usual cheap full barrier
SB(sb_lock_fails, MINE, "movq %0, %2\n movq $-1, %%rax\n lock cmpxchgq %1, %4\n movq %3, %0", OTHER)
static u64 bad_sb_vector(u64 i, u64 n) { return (u32)r[0][i][0] != n && (u32)r[1][i][0] != n; }
SB(sb_vector, MINE, "movdqa %5, %2\n lock orq $0, %4\n movq %3, %0", OTHER)
SB(sb_vector_fails, MINE, "movdqa %5, %2\n movq $-1, %%rax\n lock cmpxchgq %1, %4\n movq %3, %0", OTHER)

// ---------------- the other shapes
BODY(lb_0) { UNUSED; EACH { A = x; y = n; } }
BODY(lb_1) { UNUSED; EACH { A = y; x = n; } }
static u64 bad_lb(u64 i, u64 n) { return r[0][i][0] == n && r[1][i][0] == n; }
BODY(ww_0) { UNUSED; EACH { x = 2 * n; y = 2 * n + 1; } }
BODY(ww_1) { UNUSED; EACH { y = 2 * n; x = 2 * n + 1; } }
static u64 bad_ww(u64 i, u64 n) { return x == 2 * n && y == 2 * n; }
BODY(rw_0) { UNUSED; EACH { x = n; y = 2 * n; } }
BODY(rw_1) { UNUSED; EACH { y = 2 * n + 1; _mm_mfence(); A = x; } }
static u64 bad_rw(u64 i, u64 n) { return y == 2 * n + 1 && r[1][i][0] != n; }
BODY(w_x) { UNUSED; EACH x = n; }
BODY(w_y) { UNUSED; EACH y = n; }
BODY(r_xy) { UNUSED; EACH { A = x; B = y; } }
static u64 bad_iriw(u64 i, u64 n) { return r[2][i][0] == n && r[2][i][1] != n && r[3][i][0] == n && r[3][i][1] != n; }
BODY(pass_on) { UNUSED; EACH { const u64 v = x; A = v; y = n; } }
static u64 bad_wrc(u64 i, u64 n) { return r[1][i][0] == n && r[2][i][0] == n && r[2][i][1] != n; }

// ---------------- 16-byte vectors against integers, in one function
BODY(w_vec_int) { UNUSED; EACH { X[i].v[0] = FULL(n); y = n; } }
BODY(r_int_vec) { UNUSED; EACH { A = y; const V4 v = X[i].v[0]; B = LOW(v); } }
BODY(w_int_vec) { UNUSED; EACH { x = n; Y[P(i)].v[0] = FULL(n); } }
BODY(r_vec_int) { UNUSED; EACH { const V4 v = Y[P(i)].v[0]; const u64 b = x; A = LOW(v); B = b; } }
BODY(r_half_int) { UNUSED; EACH { V4 v = {0, 0, 0, 0}; __asm__ volatile("movhps %1, %0" : "+x"(v) : "m"(Y[P(i)].q[0])); const u64 b = x; A = ((V2)v)[1] & 0xffffffff; B = b; } }
BODY(w_stream) { UNUSED; EACH { _mm_stream_ps((float*)X[i].q, (__m128)FULL(n)); _mm_sfence(); y = n; } }
BODY(w_ymm) { UNUSED; EACH { _mm256_store_ps((float*)X[i].q, _mm256_castsi256_ps(_mm256_set1_epi32((int)n))); y = n; } }
BODY(r_ymm) { UNUSED; EACH { A = y; const __m256i v = _mm256_castps_si256(_mm256_load_ps((float*)X[i].q)); B = (u32)_mm_cvtsi128_si32(_mm256_extractf128_si256(v, 1)); } }
#define COPY87(from, to) __asm__ volatile("fildq %1\n fistpq %0" : "=m"(to) : "m"(from) : "st")   // how old compilers move 8 bytes in one piece
BODY(w_x87) { UNUSED; EACH { x = n; COPY87(n, y); } }
BODY(r_x87) { UNUSED; EACH { u64 a; COPY87(y, a); const u64 b = x; A = a; B = b; } }

// ---------------- the same when the vector access is on the other side of a call or a return
NOINLINE static V4 load_vector(const volatile V4* p) { return *p; }
NOINLINE static u64 load_int(const volatile u64* p) { return *p; }
NOINLINE static void store_vector(volatile V4* p, u64 v) { *p = FULL(v); }
NOINLINE static void store_int(volatile u64* p, u64 v) { *p = v; }
BODY(w_int_call_vec) { UNUSED; EACH { x = n; store_vector(&Y[P(i)].v[0], n); } }
BODY(w_call_int_vec) { UNUSED; EACH { store_int(&x, n); Y[P(i)].v[0] = FULL(n); } }
BODY(r_call_vec_int) { UNUSED; EACH { const V4 v = load_vector(&Y[P(i)].v[0]); const u64 b = x; A = LOW(v); B = b; } }
BODY(r_vec_call_int) { UNUSED; EACH { const V4 v = Y[P(i)].v[0]; A = LOW(v); B = load_int(&x); } }

// ---------------- given up below --tso=paranoid (compiler/docs/COMPILER.md, "Memory ordering")
BODY(w_vec_vec) { UNUSED; EACH { X[i].v[0] = FULL(n); Y[P(i)].v[0] = FULL(n); } }
BODY(r_vec_vec) { UNUSED; EACH { const V4 a = Y[P(i)].v[0], b = X[i].v[0]; A = LOW(a); B = LOW(b); } }
BODY(w_float_vec) { UNUSED; EACH { X[i].f[0] = (float)n; Y[P(i)].v[0] = FULL(n); } }
BODY(r_vec_float) { UNUSED; EACH { const V4 a = Y[P(i)].v[0]; const float b = X[i].f[0]; A = LOW(a); B = (u64)b; } }
BODY(w_floats) { UNUSED; EACH { X[i].f[0] = X[i].f[1] = X[i].f[2] = X[i].f[3] = (float)n; Y[P(i)].f[0] = (float)n; } }
BODY(r_floats) { UNUSED; EACH { const float a = Y[P(i)].f[0]; const float b = X[i].f[0] + X[i].f[1] + X[i].f[2] + X[i].f[3]; r[id][i][0] = 0; *(float*)&A = a; r[id][i][1] = 0; *(float*)&B = b; } }
static u64 bad_floats(u64 i, u64 n) { return *(float*)&r[1][i][0] == (float)n && *(float*)&r[1][i][1] != 4 * (float)n; }

// ---------------- the engine
static const Test* now;
static u64 found;
static void meet(u64 count, u64* turn) {   // (locked operations only: it works in a build without memory ordering too)
  *turn += count; __atomic_fetch_add(&gate.v, 1, __ATOMIC_SEQ_CST);
  while (__atomic_fetch_add(&gate.v, 0, __ATOMIC_SEQ_CST) < *turn) __builtin_ia32_pause();
}
static void skew(u64 n, u64 id) { for (u64 w = (n * (id ? 11 : 7)) & 63; w; --w) __builtin_ia32_pause(); }
static void rounds(u64 id) {
  const Test* t = now; u64 turn = 0, bad = 0;
  for (u64 n = 1; n <= ROUNDS / t->scale; ++n) {
    meet(t->threads, &turn); skew(n, id);
    t->run[id](n, id);
    meet(t->threads, &turn);
    if (!id) EACH bad += t->bad(i, n);
  }
  if (!id) found = bad;
}

// A flag in a thread's own stack frame, whose address another thread has: how code waits for work it handed out. FEX, and --tso=full with it, takes
// what is addressed through RSP for private.
static Cell* volatile frame;
static u64 seen;
#define EIGHT(M) M(0) M(1) M(2) M(3) M(4) M(5) M(6) M(7)
#define MANY (QUIET > 1 ? 100 : 60000)
static void stack_flag_read(u64 id) {
  Cell mine[8] __attribute__((aligned(128))); u64 turn = 0, bad = 0;
  if (id) { for (int k = 0; k < 8; ++k) mine[k].q[0] = 0; frame = mine; }
  for (u64 n = 1; n <= MANY; ++n) {
    meet(2, &turn); skew(n, id);
#define W(k) X[k * 5].q[0] = n; f[k].q[0] = n;
#define R(k) { const u64 a = mine[k].q[0], b = X[k * 5].q[0]; bad += a == n && b != n; }
    if (!id) { Cell* const f = frame; EIGHT(W) } else { EIGHT(R) }
#undef W
#undef R
  }
  meet(2, &turn);
  if (id) seen = bad;
}
static void stack_flag_write(u64 id) {
  Cell mine[8] __attribute__((aligned(128))); u64 turn = 0, bad = 0;
  if (!id) { for (int k = 0; k < 8; ++k) mine[k].q[0] = 0; frame = mine; }
  for (u64 n = 1; n <= MANY; ++n) {
    meet(2, &turn); skew(n, id);
#define W(k) X[k * 5].q[0] = n; mine[k].q[0] = n;
#define R(k) { const u64 a = f[k].q[0], b = X[k * 5].q[0]; bad += a == n && b != n; }
    if (!id) { EIGHT(W) } else { Cell* const f = frame; EIGHT(R) }
  }
  meet(2, &turn);
  if (id) seen = bad;
}

// One thread writes a value whose parts are equal, the other reads it. x86-64 promises one piece for an aligned access up to 8 bytes, for a smaller one
// anywhere inside 8 aligned bytes, and for 16 aligned bytes on every CPU with AVX.
static volatile u64 stop;
static u64 torn[3];
static void pieces(u64 id) {
  u64 bad[3] = {0, 0, 0};
  if (!id) for (u32 n = 1; !stop; ++n) { X[0].q[0] = n | (u64)n << 32; AT4(X[1].b + 2) = (n & 0xffff) * 0x10001u; X[2].v[0] = FULL(n); }
  else {
    for (u64 k = 0; k < (QUIET > 1 ? 20000 : 3000000); ++k) {
      const u64 a = X[0].q[0]; const u32 b = AT4(X[1].b + 2); const V4 v = X[2].v[0]; const V2 w = (V2)v;
      bad[0] += (u32)a != a >> 32; bad[1] += (b & 0xffff) != b >> 16; bad[2] += w[0] != w[1];
    }
    for (int k = 0; k < 3; ++k) torn[k] = bad[k];
    stop = 1;
  }
}

// Waiting for another thread in loops that only load: a load that is moved out of its loop hangs here.
static struct { volatile u64 q; char p0[120]; volatile u32 d; char p1[124]; volatile uint16_t w; char p2[126]; volatile uint8_t b; char p3[127]; volatile u64 data; u64 sum; } spin __attribute__((aligned(128)));
static void spins(u64 id) {
  enum { TURNS = QUIET > 1 ? 2000 : 100000 }; u64 bad = 0;
  for (u64 n = 1; n <= TURNS; ++n) {
    if (!id) { spin.data = n; spin.q = n; while (spin.d != (u32)n) {} spin.sum += spin.data == 2 * n; spin.data = 3 * n; spin.w = (uint16_t)n; while (spin.b != (uint8_t)n) {} }
    else { while (spin.q != n) {} bad += spin.data != n; spin.data = 2 * n; spin.d = (u32)n; while (spin.w != (uint16_t)n) {} bad += spin.data != 3 * n; spin.b = (uint8_t)n; }
  }
  if (id) seen = bad;
}

// Every locked operation, from four threads at once: a lost update changes a sum. The last two are not aligned, inside 16 bytes.
static struct { u64 inc, add, xadd, sub, dec, bits, flip, neg, cas; u32 word; uint16_t half; uint8_t byte; } count __attribute__((aligned(64)));
static struct { u64 lo, hi; } pair __attribute__((aligned(16)));
static uint8_t odd[32] __attribute__((aligned(16)));
static void locked(u64 id) {
  for (u64 k = 0; k < (QUIET > 1 ? 2000 : 50000); ++k) {
    u64 one = 1; u32 step = 1; const u64 bit = id * 16 + (k & 15);
    __asm__ volatile("lock incq %0" : "+m"(count.inc) : : "cc"); __asm__ volatile("lock addq %1, %0" : "+m"(count.add) : "r"(id + 1) : "cc");
    __asm__ volatile("lock xaddq %1, %0" : "+m"(count.xadd), "+r"(one) : : "cc"); __asm__ volatile("lock subq %1, %0" : "+m"(count.sub) : "r"(id + 1) : "cc");
    __asm__ volatile("lock decq %0" : "+m"(count.dec) : : "cc"); __asm__ volatile("lock negq %0" : "+m"(count.neg) : : "cc");
    __asm__ volatile("lock btsq %1, %0" : "+m"(count.bits) : "r"(bit) : "cc"); __asm__ volatile("lock btrq %1, %0" : "+m"(count.bits) : "r"(bit) : "cc");
    __asm__ volatile("lock orq %1, %0" : "+m"(count.bits) : "r"(1ull << bit) : "cc"); __asm__ volatile("lock andq %1, %0" : "+m"(count.bits) : "r"(~(1ull << (bit ^ 1))) : "cc");
    __asm__ volatile("lock xorq %1, %0" : "+m"(count.flip) : "r"(k << (id * 16)) : "cc");
    __asm__ volatile("lock addl $3, %0" : "+m"(count.word) : : "cc"); __asm__ volatile("lock addw $3, %0" : "+m"(count.half) : : "cc"); __asm__ volatile("lock addb $3, %0" : "+m"(count.byte) : : "cc");
    u64 old = count.cas; while (!__atomic_compare_exchange_n(&count.cas, &old, old + id, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {}
    u64 lo = 0, hi = 0; uint8_t ok; do __asm__ volatile("lock cmpxchg16b %1; setz %0" : "=q"(ok), "+m"(pair), "+a"(lo), "+d"(hi) : "b"(lo + 1), "c"(hi - 1) : "cc"); while (!ok);
    __asm__ volatile("lock incq %0" : "+m"(*(u64*)(odd + 3)) : : "cc"); __asm__ volatile("lock xaddl %1, %0" : "+m"(*(u32*)(odd + 17)), "+r"(step) : : "cc");
  }
}

static const Test tests[] = {
  {"order_message", 2, 1, {w_xy, r_yx}, bad_mp}, {"order_message_small", 2, 1, {w_small, r_small}, bad_small}, {"order_message_float", 2, 1, {w_float, r_float}, bad_mp},
  {"order_message_line", 2, 1, {w_line, r_line}, bad_mp}, {"order_message_page", 2, 1, {w_page, r_page}, bad_mp}, {"order_message_odd_flag", 2, 1, {w_odd, r_odd}, bad_mp},
  {"order_message_locked", 2, 2, {w_lock, r_lock}, bad_mp}, {"order_message_failed", 2, 1, {w_xy, r_casfail}, bad_mp}, {"order_message_rep", 2, 4, {w_rep, r_rep}, bad_mp},
  {"witness_store_buffer", 2, 1, {sb_plain_0, sb_plain_1}, bad_sb}, {"order_buffer_mfence", 2, 1, {sb_mfence_0, sb_mfence_1}, bad_sb},
  {"order_buffer_xchg", 2, 1, {sb_xchg_0, sb_xchg_1}, bad_sb}, {"order_buffer_xadd", 2, 1, {sb_xadd_0, sb_xadd_1}, bad_sb}, {"order_buffer_cmpxchg", 2, 1, {sb_cmpxchg_0, sb_cmpxchg_1}, bad_sb},
  {"order_buffer_locked", 2, 1, {sb_lock_other_0, sb_lock_other_1}, bad_sb}, {"order_buffer_failed", 2, 1, {sb_lock_fails_0, sb_lock_fails_1}, bad_sb},
  {"order_buffer_vector", 2, 1, {sb_vector_0, sb_vector_1}, bad_sb_vector}, {"order_buffer_vector_failed", 2, 1, {sb_vector_fails_0, sb_vector_fails_1}, bad_sb_vector},
  {"order_load_buffer", 2, 1, {lb_0, lb_1}, bad_lb}, {"order_two_writers", 2, 1, {ww_0, ww_1}, bad_ww}, {"order_write_read", 2, 1, {rw_0, rw_1}, bad_rw},
  {"order_iriw", 4, 1, {w_x, w_y, r_xy, r_yx}, bad_iriw}, {"order_pass_on", 3, 1, {w_x, pass_on, r_yx}, bad_wrc},
  {"order_vector_data", 2, 1, {w_vec_int, r_int_vec}, bad_mp}, {"order_vector_flag", 2, 1, {w_int_vec, r_vec_int}, bad_mp}, {"order_half_flag", 2, 1, {w_int_vec, r_half_int}, bad_mp},
  {"order_stream", 2, 2, {w_stream, r_int_vec}, bad_mp}, {"order_ymm_data", 2, 1, {w_ymm, r_ymm}, bad_mp},
  {"call_vector_store", 2, 1, {w_int_call_vec, r_vec_int}, bad_mp}, {"call_int_store", 2, 1, {w_call_int_vec, r_vec_int}, bad_mp},
  {"call_vector_load", 2, 1, {w_int_vec, r_call_vec_int}, bad_mp}, {"call_int_load", 2, 1, {w_int_vec, r_vec_call_int}, bad_mp},
  {"loose_vectors", 2, 1, {w_vec_vec, r_vec_vec}, bad_mp}, {"loose_vector_float", 2, 1, {w_float_vec, r_vec_float}, bad_mp}, {"loose_float_run", 2, 1, {w_floats, r_floats}, bad_floats},
  {"order_x87_flag", 2, 1, {w_x87, r_x87}, bad_mp},
};

EXPORT void _start(void) {
  for (u64 k = 0; k < sizeof tests / sizeof *tests; ++k) {
    const Test* t = &tests[k];
    for (int i = 0; i < N; ++i) { for (int q = 0; q < 16; ++q) X[i].q[q] = Y[i].q[q] = Z[i].q[q] = 0; for (int w = 0; w < 4; ++w) r[w][i][0] = r[w][i][1] = 0; }
    now = t; gate.v = 0; host_threads(rounds, t->threads); host_report(t->name, found);
  }
  for (int k = 0; k < 2; ++k) {
    for (int i = 0; i < N; ++i) X[i].q[0] = 0;
    gate.v = 0; host_threads(k ? stack_flag_write : stack_flag_read, 2); host_report(k ? "loose_stack_flag_write" : "loose_stack_flag_read", seen);
  }
  for (int i = 0; i < 3; ++i) for (int q = 0; q < 16; ++q) X[i].q[q] = 0;
  host_threads(pieces, 2); host_report("order_torn_8", torn[0]); host_report("order_torn_4_inside_8", torn[1]); host_report("whole_torn_16", torn[2]);
  host_threads(spins, 2); host_report("order_spin", seen); host_report("order_spin_lost", (QUIET > 1 ? 2000 : 100000) - spin.sum);
  host_threads(locked, 4);
  host_report_mem("locked_sums", &count, sizeof count); host_report("locked_pair_low", pair.lo); host_report("locked_pair_high", pair.hi); host_report_mem("locked_unaligned", odd, sizeof odd);
}
