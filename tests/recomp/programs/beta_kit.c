// SPDX-License-Identifier: GPL-3.0-or-later
#include "guest.h"
EXPORT const u32 kit_table[16] = {3, 1, 4, 1, 5, 9, 2, 6, 5, 3, 5, 8, 9, 7, 9, 3};
EXPORT u64 kit_hash(const void* p, u64 n) { u64 h = 0xcbf29ce484222325ull; for (u64 i = 0; i < n; ++i) h = (h ^ ((const uint8_t*)p)[i]) * 0x100000001b3ull; return h; }
EXPORT u64 kit_fold(u64 (*fn)(u64), u64 n) { u64 h = 1; for (u64 i = 0; i < n; ++i) h = mix(h, fn(i + kit_table[i & 15])); return h; }
