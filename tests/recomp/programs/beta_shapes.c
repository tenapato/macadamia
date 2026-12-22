// SPDX-License-Identifier: GPL-3.0-or-later
#include "guest.h"
extern u64 kit_hash(const void* p, u64 n);
EXPORT double shapes_total(u64 n) { double t = 0; for (u64 i = 1; i <= n; ++i) t += host_scale(1.0 / (double)i, 0.75); return t; }
EXPORT u64 shapes_chain(u64 x) { u64 v[4] = {x, x * 3, x * 5, ~x}; return kit_hash(v, sizeof v); }
