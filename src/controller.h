/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef NGC_CONTROLLER_H
#define NGC_CONTROLLER_H

#include "nut.h"
#include "publish.h"
#include "state_store.h"

enum ngc_controller_phase {
    NGC_CTRL_CLOSED, NGC_CTRL_STARTUP, NGC_CTRL_READY,
    NGC_CTRL_READBACK, NGC_CTRL_BLOCKED
};

enum ngc_controller_fault {
    NGC_CTRL_NO_FAULT, NGC_CTRL_BAD_CONFIG, NGC_CTRL_STORAGE,
    NGC_CTRL_PUBLICATION, NGC_CTRL_RECONCILE, NGC_CTRL_TIMEOUT,
    NGC_CTRL_CLOCK
};

enum ngc_controller_result {
    NGC_CTRL_ERROR, NGC_CTRL_WAIT_STARTUP, NGC_CTRL_UNCHANGED,
    NGC_CTRL_CHECKPOINTED, NGC_CTRL_PUBLISHED, NGC_CTRL_WAIT_READBACK,
    NGC_CTRL_CONFIRMED
};

struct ngc_controller {
    struct ngc_store store;
    struct ngc_publisher publisher;
    struct ngc_group state;
    enum ngc_controller_phase phase;
    enum ngc_controller_fault fault;
    bool seen_clock;
    uint64_t last_ms;
    uint64_t readback_timeout_ms;
    uint64_t deadline_ms;
    unsigned confirmed_group;
    unsigned previous_group;
};

#define NGC_CONTROLLER_INITIALIZER { .store = NGC_STORE_INITIALIZER, \
                                     .publisher = NGC_PUBLISH_INITIALIZER }

/* Owns locks until close. Mode-specific trusted directories.
 * Initial creation is explicit and requires an initial fresh ONLINE
 * snapshot with both file and advertised group zero. A restored mismatch
 * blocks rather than issuing an inferred reset or replay. */
bool ngc_controller_open(struct ngc_controller *c, const struct ngc_config *config,
                         int state_dir, int publish_dir, gid_t reader_gid,
                         bool allow_initialise, uint64_t readback_timeout_ms);
void ngc_controller_close(struct ngc_controller *c);

/* A fresh, completed NUT observation acquired after the previous step.
 * NULL means a completed failed/unavailable observation, not an idle tick.
 * No cached snapshots. Only a fresh matching read-back confirms a write.
 * Store and file commits currently run synchronously. */
enum ngc_controller_result ngc_controller_observe(struct ngc_controller *c,
                                                   uint64_t now_ms,
                                                   const struct ngc_nut_snapshot *snapshot);
/* Enforce read-back expiry without an observation. No disk or NUT I/O.
 * No valid observation exactly at the deadline can confirm a write. */
bool ngc_controller_tick(struct ngc_controller *c, uint64_t now_ms);

#endif
