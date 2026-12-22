// SPDX-License-Identifier: GPL-3.0-or-later
// Program "bench": how fast recompiled code runs (run.py --bench).
// Each kernel reports its result and, as ns_<name>, the best time of several runs.
#include "guest.h"

static u64 rng;
static u64 next(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

typedef struct Node { struct Node* next; u64 key; u32 hits, pad; } Node;
static Node nodes[4096]; static Node* table[1024];
NOINLINE static u64 lists(void) {   // pointer chasing and small writes: many ordered loads
  for (int i = 0; i < 1024; ++i) table[i] = 0;
  for (int i = 0; i < 4096; ++i) { const u64 k = next(); nodes[i] = (Node){table[k & 1023], k, 0, 0}; table[k & 1023] = &nodes[i]; }
  u64 h = 1;
  for (int r = 0; r < 100000; ++r) { const u64 k = nodes[next() & 4095].key; Node* n = table[k & 1023]; while (n->key != k) n = n->next; h += ++n->hits; }
  return h;
}
typedef struct { float m[4][4]; } Matrix;
static Matrix pose[64], world[64];
NOINLINE static void multiply(Matrix* out, const Matrix* a, const Matrix* b) {
  for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) { float s = 0; for (int k = 0; k < 4; ++k) s += a->m[i][k] * b->m[k][j]; out->m[i][j] = s; }
}
NOINLINE static u64 matrices(void) {   // a skeleton's matrices, as games compute them
  for (int n = 0; n < 64; ++n) for (int i = 0; i < 16; ++i) pose[n].m[i / 4][i % 4] = (i % 5 == 0) + (float)(int)(next() & 1023) * 0x1p-14f;
  for (int r = 0; r < 400; ++r) { world[0] = pose[r & 63]; for (int n = 1; n < 64; ++n) multiply(&world[n], &world[(n - 1) / 2], &pose[n]); }
  u64 h = 2; for (int i = 0; i < 16; ++i) h = mix(h, bitsf(world[63].m[i / 4][i % 4])); return h;
}
typedef float V4 __attribute__((vector_size(16)));
static V4 poseV[64][4], worldV[64][4];
NOINLINE static void multiply4(V4* out, const V4* a, const V4* b) {
  for (int i = 0; i < 4; ++i) { const V4 r = a[i]; out[i] = __builtin_shufflevector(r, r, 0, 0, 0, 0) * b[0] + __builtin_shufflevector(r, r, 1, 1, 1, 1) * b[1]
    + __builtin_shufflevector(r, r, 2, 2, 2, 2) * b[2] + __builtin_shufflevector(r, r, 3, 3, 3, 3) * b[3]; }
}
NOINLINE static u64 simd(void) {   // the same with vector instructions
  for (int n = 0; n < 64; ++n) for (int i = 0; i < 16; ++i) poseV[n][i / 4][i % 4] = (i % 5 == 0) + (float)(int)(next() & 1023) * 0x1p-14f;
  for (int r = 0; r < 400; ++r) { for (int i = 0; i < 4; ++i) worldV[0][i] = poseV[r & 63][i]; for (int n = 1; n < 64; ++n) multiply4(worldV[n], worldV[(n - 1) / 2], poseV[n]); }
  u64 h = 6; for (int i = 0; i < 16; ++i) h = mix(h, bitsf(worldV[63][i / 4][i % 4])); return h;
}
static V4 skinned[1024], vertices[1024]; static u32 bone[1024];
NOINLINE static void skin(V4* out, const V4* in, const u32* which, V4 (*m)[4], long n) {   // an integer load, vector loads and a vector store in each step
  for (long i = 0; i < n; ++i) { const V4* b = m[which[i]]; const V4 v = in[i];
    out[i] = __builtin_shufflevector(v, v, 0, 0, 0, 0) * b[0] + __builtin_shufflevector(v, v, 1, 1, 1, 1) * b[1] + __builtin_shufflevector(v, v, 2, 2, 2, 2) * b[2] + b[3]; }
}
NOINLINE static u64 skinning(void) {
  for (int n = 0; n < 64; ++n) for (int i = 0; i < 16; ++i) poseV[n][i / 4][i % 4] = (i % 5 == 0) + (float)(int)(next() & 1023) * 0x1p-14f;
  for (int i = 0; i < 1024; ++i) { bone[i] = next() & 63; for (int k = 0; k < 4; ++k) vertices[i][k] = (float)(int)(next() & 1023); }
  for (int r = 0; r < 60; ++r) skin(skinned, vertices, bone, poseV, 1024);
  u64 h = 7; for (int i = 0; i < 1024; i += 13) h = mix(h, bitsf(skinned[i][i & 3])); return h;
}
static int less_u32(const void* a, const void* b) { return *(const u32*)a < *(const u32*)b; }
static u32 items[20000];
NOINLINE static void sort(u32* a, long n, int (*less)(const void*, const void*)) {   // indirect calls
  while (n > 1) {
    const u32 pivot = a[n / 2]; long i = 0, j = n - 1;
    while (i <= j) { while (less(&a[i], &pivot)) ++i; while (less(&pivot, &a[j])) --j; if (i <= j) { const u32 t = a[i]; a[i++] = a[j]; a[j--] = t; } }
    if (j + 1 < n - i) { sort(a, j + 1, less); a += i; n -= i; } else { sort(a + i, n - i, less); n = j + 1; }
  }
}
NOINLINE static u64 sorting(void) { for (int i = 0; i < 20000; ++i) items[i] = (u32)next(); sort(items, 20000, less_u32); u64 h = 3; for (int i = 0; i < 20000; i += 97) h = mix(h, items[i]); return h; }
static uint8_t bytes[65536];
NOINLINE static u64 hashing(void) { for (int i = 0; i < 65536; ++i) bytes[i] = (uint8_t)next(); u64 h = 4; for (int r = 0; r < 10; ++r) for (int i = 0; i < 65536; ++i) h = (h ^ bytes[i]) * 0x100000001b3ull; return h; }
static float samples[8192], mixed[8192];
NOINLINE static u64 audio(void) {   // plain array loops: vector loads and stores
  for (int i = 0; i < 8192; ++i) samples[i] = (float)(int)(next() & 0xffff) * 0x1p-16f;
  for (int r = 0; r < 300; ++r) { const float g = 0.5f + (float)(r & 7) * 0.0625f; for (int i = 0; i < 8192; ++i) mixed[i] = mixed[i] * 0.75f + samples[i] * g; }
  u64 h = 5; for (int i = 0; i < 8192; i += 61) h = mix(h, bitsf(mixed[i])); return h;
}
#define BENCH(name) do { u64 best = ~0ull, v = 0; for (int i = 0; i < 25; ++i) { rng = 0x9e3779b97f4a7c15ull; const u64 t = host_clock(); v = name(); \
  const u64 d = host_clock() - t; if (d < best) best = d; } host_report(#name, v); host_report("ns_" #name, best); } while (0)
EXPORT void _start(void) { BENCH(lists); BENCH(matrices); BENCH(simd); BENCH(skinning); BENCH(sorting); BENCH(hashing); for (int i = 0; i < 8192; ++i) mixed[i] = 0; BENCH(audio); }
