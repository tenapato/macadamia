/* SPDX-License-Identifier: GPL-3.0-or-later
 * Whether the player uses the sticks or triggers, for hiding the on-screen buttons. The values are
 * SDL's: sticks -32768..32767, triggers 0..32767. */
#ifndef PAD_IN_USE_H
#define PAD_IN_USE_H
#include <stdint.h>

/* 30 % of the way, in any direction: a worn stick rests well inside of it. */
#define STICK_IN_USE 10000

static inline int stick_in_use(int x, int y) {
    return (int64_t)x*x+(int64_t)y*y>(int64_t)STICK_IN_USE*STICK_IN_USE;
}
/* From where the game gets the button too (sample_host: more than 30 of 255). */
static inline int trigger_in_use(int v) { return v>>7>30; }
#endif
