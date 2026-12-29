/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef NGC_STATUS_RECORD_H
#define NGC_STATUS_RECORD_H

#include "runtime.h"
#include "state.h"

/* Ephemeral diagnostic format only; never valid as a controller.state.
 * Versioned explicit fields plus exact policy identity and checksum.
 * The file adapter must additionally validate the trusted directory,
 * file ownership and live process instance before presenting it. */
#define NGC_STATUS_VOLTAGE_BYTES (16u + NGC_NUT_VOLTAGE_CAPACITY)
#define NGC_STATUS_EVENT_BYTES 24u
#define NGC_STATUS_RECORD_SIZE (3968u + NGC_NUT_STATUS_CAPACITY + NGC_STATUS_VOLTAGE_BYTES + NGC_STATUS_EVENT_BYTES) /* PLAIN v9 */
#define NGC_STATUS_RECORD_TLS_SIZE (NGC_STATUS_RECORD_SIZE + NGC_STATE_TLS_SIZE - NGC_STATE_SIZE)
#define NGC_STATUS_RECORD_MAX_SIZE NGC_STATUS_RECORD_TLS_SIZE

/* Exact canonical wire size for a validated configuration, or zero. */
size_t ngc_status_record_size(const struct ngc_config *config);

struct ngc_status_record {
    uint64_t captured_ms; /* CLOCK_MONOTONIC */
    uint64_t pid;
    uint64_t start_ticks; /* Linux /proc/<pid>/stat process start time */
    struct ngc_runtime_status status;
};

enum ngc_status_record_result {
    NGC_STATUS_RECORD_OK,
    NGC_STATUS_RECORD_INVALID,
    NGC_STATUS_RECORD_MISMATCH,
    NGC_STATUS_RECORD_STALE
};

bool ngc_status_record_encode(const struct ngc_config *config,
                              const struct ngc_status_record *record,
                              unsigned char *out, size_t size);
/* Require the caller's validated configuration and monotonic read time.
 * Ages can increase, counters cannot. Expired snapshots aren't returned.
 * On failure output remains unchanged. No I/O or process probing. */
enum ngc_status_record_result ngc_status_record_decode(
    const struct ngc_config *config, const unsigned char *data, size_t size,
    uint64_t now_ms, struct ngc_status_record *out);

#endif
