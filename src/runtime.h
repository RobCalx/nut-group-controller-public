/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef NGC_RUNTIME_H
#define NGC_RUNTIME_H

#include "controller.h"
#include "status_view.h"

enum ngc_runtime_result {
    NGC_RUNTIME_IDLE, NGC_RUNTIME_OBSERVED, NGC_RUNTIME_FAILED,
    NGC_RUNTIME_STOPPING, NGC_RUNTIME_STOPPED
};

struct ngc_runtime_report {
    enum ngc_nut_result nut;
    enum ngc_controller_result controller;
    struct ngc_nut_snapshot snapshot;
};

/* Diagnostic copy of the running controller, not control authority.
 * The last completed NUT attempt is separate from the evaluator's last
 * accepted sample. A successful response may still be awaiting read-back. */
/* Calendar time is diagnostic only. UTC seconds through 9999-12-31;
 * zero means unavailable. Monotonic event age may still be known. */
#define NGC_EVENT_UTC_MAX UINT64_C(253402300799)

struct ngc_runtime_status {
    struct ngc_status_view evaluator;
    enum ngc_controller_phase phase;
    enum ngc_controller_fault fault;
    bool running;
    bool attempt_known;
    enum ngc_nut_result nut;
    uint64_t attempt_age_ms;
    bool sample_fresh;
    struct ngc_nut_snapshot last_sample; /* only meaningful for NGC_NUT_OK */
    struct ngc_nut_voltage voltage; /* UNKNOWN/all zero when unavailable */
    uint64_t voltage_age_ms; /* independent timestamp, only with voltage */
    bool event_age_known; /* first accepted battery transition in this process */
    uint64_t event_start_utc_s;
    uint64_t event_age_ms; /* elapsed event age, NOT observed battery time */
    bool file_group_known;
    unsigned file_group; /* publisher's last verified/committed value */
    bool confirmed_group_known;
    unsigned confirmed_group; /* last reconciled value, not necessarily fresh */
};

struct ngc_runtime {
    struct ngc_controller controller;
    struct ngc_nut_reader reader;
    struct ngc_nut_reader voltage_reader;
    bool voltage_enabled;
    bool voltage_disabled; /* unexpected diagnostic reaping failure */
    uint64_t next_voltage_ms;
    uint64_t voltage_ms;
    struct ngc_nut_voltage voltage;
    bool event_start_known;
    uint64_t event_start_ms; /* monotonic observation moment */
    uint64_t event_start_utc_s;
    bool opened;
    bool failed;
    bool stopping;
    uint64_t interval_ms;
    uint64_t next_query_ms;
    bool status_attempt_known;
    uint64_t status_attempt_ms;
    enum ngc_nut_result status_nut;
    struct ngc_nut_snapshot status_sample;
};

#define NGC_RUNTIME_INITIALIZER { .controller = NGC_CONTROLLER_INITIALIZER, \
                                  .reader = NGC_NUT_READER_INITIALIZER, \
                                  .voltage_reader = NGC_NUT_READER_INITIALIZER }

/* Diagnostic cadence and maximum age are independent of evaluator timing.
 * Config interval is validated in seconds. */
static inline uint64_t ngc_voltage_period_ms(const struct ngc_config *cfg)
{
    uint64_t interval = (uint64_t)cfg->interval_s * 1000u;
    return interval > 30000u ? interval : 30000u;
}

/* Isolated runtime. No root requirement, no production path.
 * One mandatory and at most one optional reader; no signal handler is installed.
 * Caller drives regular steps and owns signal handling and child reaping. */
bool ngc_runtime_open(struct ngc_runtime *r, const struct ngc_config *config,
                      int state_dir, int publish_dir, gid_t reader_gid,
                      bool allow_initialise);

/* Enable optional diagnostics only when a consumer (status snapshot) is
 * available. Never required for controller operation. */
void ngc_runtime_enable_voltage(struct ngc_runtime *r);

/* Use the real monotonic clock. Call regularly (e.g. every 20–50 ms).
 * Report is meaningful only on OBSERVED (including failed queries).
 * NUT operations and reap are nonblocking; local controller commits
 * currently execute synchronously and may wait on the filesystem. */
enum ngc_runtime_result ngc_runtime_step(struct ngc_runtime *r,
                                         struct ngc_runtime_report *report);

/* Pure inspection by the runtime owner, using the same monotonic clock.
 * Does not poll, lock, extrapolate counters or modify the runtime.
 * Invalid/unopened input or reversed clock leaves output unchanged. */
bool ngc_runtime_inspect(const struct ngc_runtime *r, uint64_t now_ms,
                         struct ngc_runtime_status *out);

/* Stop issuing queries, cancel outstanding query. No wait.
 * Continue step until STOPPED, then close; no new observations or writes. */
void ngc_runtime_stop(struct ngc_runtime *r);
/* Releases handles only when the child has been reaped. */
bool ngc_runtime_close(struct ngc_runtime *r);

#endif
