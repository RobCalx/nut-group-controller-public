/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "status_view.h"

#include <stdio.h>
#include <string.h>

static unsigned passed, failed;
static void check(const char *label, bool ok)
{
    printf("%s: %s\n", label, ok ? "PASS" : "FAIL");
    if (ok) ++passed; else ++failed;
}

static struct ngc_sample sample(enum ngc_power power, unsigned charge)
{
    return (struct ngc_sample){ power, true, charge };
}

int main(void)
{
    const struct ngc_policy p = {
        .rules = {
            { .group = 1, .use_time = true, .time_ms = 900000 },
            { .group = 2, .use_charge = true, .charge_centi = 7200 },
            { .group = 4, .use_time = true, .time_ms = 1200000,
              .use_charge = true, .charge_centi = 7000 }
        },
        .count = 3, .reset_ms = 300000, .max_gap_ms = 15000
    };
    struct ngc_group g;
    struct ngc_status_view v = {0};
    check("Initialise evaluator", ngc_group_init(&g, &p));
    check("No observation or known group before startup",
          ngc_status_project(&g, 1000, &v) && !v.state_known &&
          !v.age_known && v.observation == NGC_STATUS_UNOBSERVED &&
          v.next_group == 0 && !v.battery_advancing);
    check("Fresh mains idle and independent next criteria",
          ngc_group_step(&g, 1000, sample(NGC_POWER_ONLINE, 10000)) == NGC_STEP_UNCHANGED &&
          ngc_status_project(&g, 1000, &v) && v.state_known &&
          v.observation == NGC_STATUS_FRESH && v.power == NGC_POWER_ONLINE &&
          !v.event_active && !v.recovery_advancing &&
          v.next_group == 1 && v.next_time_group == 1 && v.next_time_ms == 900000 &&
          v.next_charge_group == 2 && v.next_charge_centi == 7200);
    check("New outage active even at group zero",
          ngc_group_step(&g, 6000, sample(NGC_POWER_BATTERY, 8000)) == NGC_STEP_UNCHANGED &&
          ngc_status_project(&g, 6000, &v) && v.event_active &&
          v.current_group == 0 && v.battery_ms == 0 && v.battery_advancing);
    check("Charge-only rule skips lower group",
          ngc_group_step(&g, 11000, sample(NGC_POWER_BATTERY, 7200)) == NGC_STEP_RAISED &&
          ngc_status_project(&g, 11000, &v) && v.current_group == 2 &&
          v.next_group == 4 && v.next_time_group == 4 &&
          v.time_remaining_ms == 1195000 && v.next_charge_centi == 7000);
    unsigned char before[sizeof g];
    memcpy(before, &g, sizeof g);
    check("Read-only projection does not add elapsed time between samples",
          ngc_status_project(&g, 13000, &v) && v.age_ms == 2000 &&
          v.battery_ms == 5000 && v.time_remaining_ms == 1195000 &&
          memcmp(before, &g, sizeof g) == 0);
    check("Exact freshness boundary", ngc_status_project(&g, 26000, &v) &&
          v.observation == NGC_STATUS_FRESH && v.battery_advancing);
    check("Stale observation preserves history without an advancing timer",
          ngc_status_project(&g, 26001, &v) &&
          v.observation == NGC_STATUS_STALE && v.state_known &&
          v.power == NGC_POWER_UNKNOWN && v.battery_ms == 5000 &&
          !v.battery_advancing && !v.recovery_advancing);
    check("Return to mains freezes battery counter",
          ngc_group_step(&g, 16000, sample(NGC_POWER_ONLINE, 9000)) == NGC_STEP_UNCHANGED &&
          ngc_status_project(&g, 16000, &v) && v.recovery_advancing &&
          !v.battery_advancing && v.battery_ms == 5000 && v.reset_remaining_ms == 300000);
    check("Observed recovery counter only",
          ngc_group_step(&g, 21000, sample(NGC_POWER_ONLINE, 9000)) == NGC_STEP_UNCHANGED &&
          ngc_status_project(&g, 23000, &v) && v.online_ms == 5000 &&
          v.reset_remaining_ms == 295000);
    check("Unknown observation interrupts recovery",
          ngc_group_step(&g, 26000, (struct ngc_sample){0}) == NGC_STEP_UNCHANGED &&
          ngc_status_project(&g, 26000, &v) && v.observation == NGC_STATUS_UNKNOWN &&
          v.current_group == 2 && v.battery_ms == 5000 && v.online_ms == 0 &&
          !v.recovery_advancing);
    check("Battery return resumes old event without crediting gap",
          ngc_group_step(&g, 31000, sample(NGC_POWER_BATTERY, 8000)) == NGC_STEP_UNCHANGED &&
          ngc_status_project(&g, 31000, &v) && v.current_group == 2 &&
          v.battery_ms == 5000 && v.battery_advancing);
    check("Highest group has no next criteria",
          ngc_group_step(&g, 36000, sample(NGC_POWER_BATTERY, 6900)) == NGC_STEP_RAISED &&
          ngc_status_project(&g, 36000, &v) && v.current_group == 4 &&
          v.next_group == 0 && v.next_time_group == 0 && v.next_charge_group == 0);
    check("Restore representation has historical counters but no freshness",
          (g.seen = false, g.last_power = NGC_POWER_UNKNOWN,
           ngc_status_project(&g, 100, &v)) && v.state_known && v.event_active &&
          v.observation == NGC_STATUS_UNOBSERVED && !v.age_known &&
          v.current_group == 4 && v.battery_ms == 10000 && !v.battery_advancing);
    check("Fresh recovery starts from zero",
          ngc_group_step(&g, 100, sample(NGC_POWER_ONLINE, 10000)) == NGC_STEP_UNCHANGED &&
          ngc_status_project(&g, 100, &v) && v.recovery_advancing &&
          v.reset_remaining_ms == 300000);
    for (uint64_t t = 5100; t <= 300100; t += 5000)
        (void)ngc_group_step(&g, t, sample(NGC_POWER_ONLINE, 10000));
    check("Confirmed reset clears counters and exposes next rules",
          ngc_status_project(&g, 300100, &v) && !v.event_active &&
          v.current_group == 0 && v.battery_ms == 0 && v.online_ms == 0 &&
          !v.recovery_advancing && v.next_group == 1);
    check("Blocked evaluator not represented as fresh",
          ngc_group_step(&g, 300099, sample(NGC_POWER_BATTERY, 0)) == NGC_STEP_ERROR &&
          ngc_status_project(&g, 300101, &v) && v.observation == NGC_STATUS_BLOCKED &&
          v.power == NGC_POWER_UNKNOWN && !v.battery_advancing);
    unsigned char previous[sizeof v];
    memcpy(previous, &v, sizeof v);
    check("Backward read clock rejected without changing output",
          !ngc_status_project(&g, 300099, &v) && memcmp(previous, &v, sizeof v) == 0);
    check("Null and invalid group rejected",
          !ngc_status_project(NULL, 300101, &v) &&
          !ngc_status_project(&g, 300101, NULL) &&
          (g.current = 3, !ngc_status_project(&g, 300101, &v)));
    printf("Status view summary: %u passed, %u failed\n", passed, failed);
    return failed != 0;
}
