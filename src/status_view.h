/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef NGC_STATUS_VIEW_H
#define NGC_STATUS_VIEW_H

#include "group.h"

/* A projection of the evaluator only. This is not publication authority,
 * a live service probe or a prediction of which rule will trigger first. */
enum ngc_status_observation {
    NGC_STATUS_UNOBSERVED,
    NGC_STATUS_FRESH,
    NGC_STATUS_UNKNOWN,
    NGC_STATUS_STALE,
    NGC_STATUS_BLOCKED
};

struct ngc_status_view {
    enum ngc_status_observation observation;
    bool age_known;
    uint64_t age_ms;
    enum ngc_power power; /* UNKNOWN unless a fresh reliable observation */
    bool state_known; /* historical counters may be available without fresh data */
    bool event_active;
    unsigned current_group;
    uint64_t battery_ms;
    uint64_t online_ms;
    uint64_t reset_ms;
    uint64_t reset_remaining_ms;
    bool battery_advancing; /* conditional on subsequent fresh observations */
    bool recovery_advancing;

    /* Zero group means no higher enabled rule of that kind.
     * Thresholds are independent: the next group need not be the next
     * group with a time rule or the next group with a charge rule. */
    unsigned next_group;
    unsigned next_time_group;
    uint64_t next_time_ms;
    uint64_t time_remaining_ms;
    unsigned next_charge_group;
    unsigned next_charge_centi;
};

/* No I/O, no state mutation, no extrapolated time.
 * Invalid/uninitialised input or reversed clock leaves output unchanged.
 * The caller must separately establish whether the evaluator snapshot
 * represents the current process/configuration and whether it is running.
 * State values are observations, never authorisation. */
bool ngc_status_project(const struct ngc_group *state, uint64_t now_ms,
                        struct ngc_status_view *out);

/* Validate the captured counters and derived thresholds against the
 * supplied exact policy. Never restore an operational evaluator. */
bool ngc_status_policy_matches(const struct ngc_status_view *view,
                               const struct ngc_policy *policy);

#endif
