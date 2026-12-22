// SPDX-License-Identifier: GPL-3.0-or-later
// What the synthetic PS4 programs share. They are freestanding x86-64 code for clang's PS4 target; nothing here comes from a game.
#pragma once
#include <stddef.h>
#include <stdint.h>
typedef uint64_t u64;
typedef uint32_t u32;

// Provided by the test host (tests/recomp/host/host.cpp), reached through the import table.
void host_report(const char* name, u64 value);
void host_report_mem(const char* name, const void* p, u64 size);
u64 host_mix(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f);
double host_scale(double a, double b);
u64 host_callback(u64 (*fn)(u64), u64 arg);        // calls back into guest code
void host_threads(void (*fn)(u64), u64 count);     // runs fn(0..count-1), each on its own thread, and joins them

u64 host_clock(void);                               // nanoseconds

#define NOINLINE __attribute__((noinline))
#define EXPORT __declspec(dllexport)   // how code for the PS4 exports a symbol: default visibility is not enough for this target
static inline u64 mix(u64 h, u64 v) { h ^= v; h *= 0x100000001b3ull; return h ^ (h >> 29); }
static inline u64 bits(double d) { u64 v; __builtin_memcpy(&v, &d, 8); return v; }
static inline u32 bitsf(float f) { u32 v; __builtin_memcpy(&v, &f, 4); return v; }
// Hides a value from the optimiser, so the operation really runs.
#define OPAQUE(x) ({ __typeof__(x) v_ = (x); __asm__ volatile("" : "+m"(v_)); v_; })
