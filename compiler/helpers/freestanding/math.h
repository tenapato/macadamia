/* SPDX-License-Identifier: GPL-3.0-or-later
 * The declarations bbr_x87.c needs, for --llvm-bin builds that have no Android sysroot. */
#pragma once
double fmod(double, double);
double remainder(double, double);
double trunc(double);
double exp2(double);
double log2(double);
double atan2(double, double);
double tan(double);
double sin(double);
double cos(double);
