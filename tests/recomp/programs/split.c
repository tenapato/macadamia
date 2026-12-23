// SPDX-License-Identifier: GPL-3.0-or-later
// Program "split": locked operations on numbers that cross 16 bytes, a cache line or a page. x86 does them in one piece. No ARM64 instruction can.
#include "guest.h"
static uint8_t area[3 * 4096] __attribute__((aligned(4096)));
static u64* volatile where;
static void add(u64 id) { (void)id; for (int i = 0; i < 50; ++i) __asm__ volatile("lock addq $1, %0" : "+m"(*where) : : "cc"); }
EXPORT void _start(void) {
  static const char* const names[4] = {"inside_16", "across_16", "across_line", "across_page"};
  static const u32 at[4] = {4, 12, 60, 4092};
  for (int k = 0; k < 4; ++k) {
    u64* p = (u64*)(area + at[k]); u64 v = 5, old = 6; where = p; *p = 1;
    __asm__ volatile("lock xaddq %1, %0" : "+m"(*p), "+r"(v) : : "cc"); __asm__ volatile("lock cmpxchgq %2, %0" : "+m"(*p), "+a"(old) : "r"(0x00000001fffffff0ull) : "cc");
    host_threads(add, 2); host_report(names[k], *p ^ v << 56);
  }
}
