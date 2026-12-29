/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef NGC_STATUS_FORMAT_H
#define NGC_STATUS_FORMAT_H

#include "runtime.h"

#define NGC_STATUS_TEXT_MAX 32768u /* bounded for all 255 configured groups */

/* Render a runtime inspection and its exact, validated policy identity.
 * utc_now_s is the caller's current UTC seconds, or zero if unavailable.
 * No I/O, clock access or control authority. Caller must refresh the
 * inspection before rendering; captured freshness is not a live probe.
 * A conditional time estimate never advances observed counters.
 * Output is unchanged on invalid arguments or insufficient capacity.
 * Stable diagnostic text, not a wire format or machine-readable API. */
bool ngc_status_format(const struct ngc_runtime_status *status,
                       enum ngc_mode mode, enum ngc_transport transport,
                       const struct ngc_policy *policy, uint64_t utc_now_s,
                       char *out, size_t capacity);

#endif
