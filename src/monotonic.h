/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef NGC_MONOTONIC_H
#define NGC_MONOTONIC_H
#include <stdbool.h>
#include <stdint.h>
#include <time.h>

/* Shared monotonic clock domain for observations, deadlines and status. */
static inline bool ngc_monotonic_ms(uint64_t *out)
{
    struct timespec t;
    if (!out || clock_gettime(CLOCK_MONOTONIC, &t) != 0 || t.tv_sec < 0 ||
        (uint64_t)t.tv_sec > (UINT64_MAX - 999u) / 1000u)
        return false;
    *out = (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u;
    return true;
}
#endif
