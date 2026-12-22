/* SPDX-License-Identifier: GPL-3.0-or-later
 * The declarations bbr_x87.c needs, for --llvm-bin builds that have no Android sysroot. */
#pragma once
#include <stddef.h>
void* memcpy(void*, const void*, size_t);
void* memset(void*, int, size_t);
