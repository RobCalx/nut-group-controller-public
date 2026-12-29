/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef NGC_GROUP_H
#define NGC_GROUP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define NGC_MAX_GROUP 255u
#define NGC_CHARGE_FULL 10000u /* hundredths of one percent */

enum ngc_power {
    NGC_POWER_UNKNOWN = 0,
    NGC_POWER_ONLINE,
    NGC_POWER_BATTERY
};

struct ngc_rule {
    unsigned group;
    bool use_time;
    uint64_t time_ms;
    bool use_charge;
    unsigned charge_centi;
};

struct ngc_policy {
    struct ngc_rule rules[NGC_MAX_GROUP];
    size_t count;
    uint64_t reset_ms;
    uint64_t max_gap_ms;
};

/* A fresh observation at now_ms (monotonic; supplied by caller).
 * Unavailable/stale/ambiguous status must be UNKNOWN. Charge is optional.
 */
struct ngc_sample {
    enum ngc_power power;
    bool charge_valid;
    unsigned charge_centi;
};

enum ngc_step {
    NGC_STEP_ERROR = -1,
    NGC_STEP_UNCHANGED = 0,
    NGC_STEP_RAISED,
    NGC_STEP_RESET
};

/* Internal state, exposed for deterministic inspection in this stage.
 * Initialise with ngc_group_init; do not modify fields directly.
 * A new instance is not authority to overwrite a deployed control record.
 */
struct ngc_group {
    struct ngc_policy policy;
    bool initialised;
    bool blocked;
    bool seen;
    bool known; /* valid observation or restored record; not publication authority */
    bool active;
    unsigned current;
    uint64_t battery_ms;
    uint64_t online_ms;
    uint64_t last_ms;
    enum ngc_power last_power;
};

bool ngc_policy_valid(const struct ngc_policy *policy);
bool ngc_group_init(struct ngc_group *state, const struct ngc_policy *policy);
enum ngc_step ngc_group_step(struct ngc_group *state, uint64_t now_ms,
                             struct ngc_sample sample);

#endif
