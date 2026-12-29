/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "group.h"

#include <stdio.h>
#include <stdlib.h>

static unsigned passed, failed;

static void check(const char *name, bool ok)
{
    printf("%s: %s\n", name, ok ? "PASS" : "FAIL");
    if (ok)
        ++passed;
    else
        ++failed;
}

static struct ngc_policy policy(void)
{
    return (struct ngc_policy) {
        .count = 3, .reset_ms = 300000, .max_gap_ms = 10000,
        .rules = {
            { .group = 1, .use_time = true, .time_ms = 60000,
              .use_charge = true, .charge_centi = 9000 },
            { .group = 2, .use_time = true, .time_ms = 300000,
              .use_charge = true, .charge_centi = 7500 },
            { .group = 6, .use_time = true, .time_ms = 1800000,
              .use_charge = true, .charge_centi = 3000 }
        }
    };
}

static enum ngc_step sample(struct ngc_group *s, uint64_t now,
                            enum ngc_power power, unsigned charge)
{
    return ngc_group_step(s, now, (struct ngc_sample) {
        .power = power, .charge_valid = true, .charge_centi = charge
    });
}

/* Poll every five seconds up to the exact requested timestamp. */
static enum ngc_step advance(struct ngc_group *s, uint64_t to,
                             enum ngc_power power, unsigned charge)
{
    while (to > s->last_ms && to - s->last_ms > 5000) {
        if (sample(s, s->last_ms + 5000, power, charge) == NGC_STEP_ERROR)
            return NGC_STEP_ERROR;
    }
    return sample(s, to, power, charge);
}

static struct ngc_group init(void)
{
    struct ngc_group s = {0};
    struct ngc_policy p = policy();
    if (!ngc_group_init(&s, &p))
        abort();
    return s;
}

static void validation_tests(void)
{
    struct ngc_policy p = policy();
    check("Valid ordered policy", ngc_policy_valid(&p));
    check("NULL policy refused", !ngc_policy_valid(NULL));
    p.count = 0;
    check("Empty policy refused", !ngc_policy_valid(&p));
    p.count = NGC_MAX_GROUP + 1;
    check("Oversized policy refused", !ngc_policy_valid(&p));
    p = policy(); p.rules[0].group = 0;
    check("Group zero reserved", !ngc_policy_valid(&p));
    p = policy(); p.rules[2].group = 256;
    check("Group 256 refused", !ngc_policy_valid(&p));
    p = policy(); p.rules[1].group = 1;
    check("Duplicate and unordered group refused", !ngc_policy_valid(&p));
    p = policy(); p.rules[0].use_time = false; p.rules[0].use_charge = false;
    check("Rule with no criterion refused", !ngc_policy_valid(&p));
    p = policy(); p.rules[1].time_ms = 59999;
    check("Decreasing time threshold refused", !ngc_policy_valid(&p));
    p = policy(); p.rules[1].charge_centi = 9100;
    check("Increasing charge threshold refused", !ngc_policy_valid(&p));
    p = policy(); p.rules[0].charge_centi = 10001;
    check("Charge beyond 100 percent refused", !ngc_policy_valid(&p));
    p = policy(); p.reset_ms = 0;
    check("Zero reset delay refused", !ngc_policy_valid(&p));
    p = policy(); p.max_gap_ms = 0;
    check("Zero freshness gap refused", !ngc_policy_valid(&p));
    p = policy(); p.rules[0].use_charge = false;
    p.rules[1].use_time = false; p.rules[2].group = 255;
    check("Sparse groups and independent optional criteria accepted",
          ngc_policy_valid(&p));
    check("NULL state refused", !ngc_group_init(NULL, &p));
    struct ngc_group s = {0};
    check("Uninitialised evaluator refused",
          sample(&s, 0, NGC_POWER_BATTERY, 0) == NGC_STEP_ERROR);
    check("NULL evaluator refused",
          sample(NULL, 0, NGC_POWER_BATTERY, 0) == NGC_STEP_ERROR);
    check("Evaluator owns validated policy", ngc_group_init(&s, &p));
    p.rules[2].group = 1;
    check("Caller policy mutation cannot change evaluator",
          sample(&s, 0, NGC_POWER_BATTERY, 0) == NGC_STEP_RAISED &&
          s.current == 255);
}

static void timing_tests(void)
{
    struct ngc_group s = init();
    check("Online low charge never starts an event",
          sample(&s, 0, NGC_POWER_ONLINE, 1000) == NGC_STEP_UNCHANGED &&
          !s.active && s.current == 0);
    check("First on-battery sample starts at zero elapsed",
          sample(&s, 5000, NGC_POWER_BATTERY, 10000) == NGC_STEP_UNCHANGED &&
          s.active && s.battery_ms == 0);
    check("One millisecond before first threshold",
          advance(&s, 64999, NGC_POWER_BATTERY, 10000) == NGC_STEP_UNCHANGED &&
          s.current == 0 && s.battery_ms == 59999);
    check("Exact first time threshold raises group 1",
          sample(&s, 65000, NGC_POWER_BATTERY, 10000) == NGC_STEP_RAISED &&
          s.current == 1);
    check("Exact second time threshold raises group 2 despite full charge",
          advance(&s, 305000, NGC_POWER_BATTERY, 10000) == NGC_STEP_RAISED &&
          s.current == 2);
    check("Duplicate timestamp adds no duration",
          sample(&s, 305000, NGC_POWER_BATTERY, 10000) == NGC_STEP_UNCHANGED &&
          s.battery_ms == 300000);
    check("Time threshold remains active without usable charge",
          ngc_group_step(&s, 310000, (struct ngc_sample) {
              .power = NGC_POWER_BATTERY, .charge_valid = false
          }) == NGC_STEP_UNCHANGED &&
          s.battery_ms == 305000 && s.current == 2);

    s = init();
    check("Charge just above threshold does not raise",
          sample(&s, 0, NGC_POWER_BATTERY, 9001) == NGC_STEP_UNCHANGED);
    check("Exact battery threshold raises group 1 before time",
          sample(&s, 5000, NGC_POWER_BATTERY, 9000) == NGC_STEP_RAISED &&
          s.current == 1);
    check("75 percent raises group 2 before 300 seconds",
          sample(&s, 10000, NGC_POWER_BATTERY, 7500) == NGC_STEP_RAISED &&
          s.current == 2);
    check("Rising measured charge cannot reduce group",
          sample(&s, 15000, NGC_POWER_BATTERY, 10000) == NGC_STEP_UNCHANGED &&
          s.current == 2);
    s = init();
    check("Deeply discharged battery skips directly to highest group",
          sample(&s, 0, NGC_POWER_BATTERY, 3000) == NGC_STEP_RAISED &&
          s.current == 6);
    s = init();
    check("Invalid numeric charge cannot qualify",
          sample(&s, 0, NGC_POWER_BATTERY, 10001) == NGC_STEP_UNCHANGED &&
          s.current == 0);
    check("Missing charge cannot be treated as zero",
          ngc_group_step(&s, 5000, (struct ngc_sample) {
              .power = NGC_POWER_BATTERY, .charge_valid = false
          }) == NGC_STEP_UNCHANGED && s.current == 0);
    check("Time can still trigger despite invalid charge",
          advance(&s, 60000, NGC_POWER_BATTERY, 10001) == NGC_STEP_RAISED &&
          s.current == 1);
}

static void freeze_tests(void)
{
    struct ngc_group s = init();
    sample(&s, 0, NGC_POWER_BATTERY, 7500);
    advance(&s, 600000, NGC_POWER_BATTERY, 7500);
    check("First 10 minutes accumulated", s.battery_ms == 600000 && s.current == 2);
    check("Online transition freezes group and time",
          sample(&s, 605000, NGC_POWER_ONLINE, 1000) == NGC_STEP_UNCHANGED &&
          s.battery_ms == 600000 && s.current == 2 && s.online_ms == 0);
    advance(&s, 625000, NGC_POWER_ONLINE, 1000);
    check("20 seconds online do not escalate or reset",
          s.battery_ms == 600000 && s.current == 2 && s.online_ms == 20000);
    check("Battery return resumes old event without crediting online time",
          sample(&s, 630000, NGC_POWER_BATTERY, 9500) == NGC_STEP_UNCHANGED &&
          s.current == 2 && s.online_ms == 0 && s.battery_ms == 600000);
    check("Next battery interval adds to original event",
          sample(&s, 635000, NGC_POWER_BATTERY, 9500) == NGC_STEP_UNCHANGED &&
          s.battery_ms == 605000);
    sample(&s, 640000, NGC_POWER_ONLINE, 10000);
    check("299.999 seconds stable mains retain event",
          advance(&s, 939999, NGC_POWER_ONLINE, 10000) == NGC_STEP_UNCHANGED &&
          s.active && s.current == 2 && s.battery_ms == 605000);
    check("Exactly 300 seconds stable mains reset all event fields",
          sample(&s, 940000, NGC_POWER_ONLINE, 10000) == NGC_STEP_RESET &&
          !s.active && s.current == 0 && s.battery_ms == 0 && s.online_ms == 0);
    check("Idle reset emitted once",
          sample(&s, 945000, NGC_POWER_ONLINE, 10000) == NGC_STEP_UNCHANGED);
    check("New outage can raise group again",
          sample(&s, 950000, NGC_POWER_BATTERY, 9000) == NGC_STEP_RAISED &&
          s.current == 1 && s.battery_ms == 0);

    s = init();
    sample(&s, 0, NGC_POWER_BATTERY, 10000);
    sample(&s, 5000, NGC_POWER_ONLINE, 10000);
    check("Event with no raised group still clears after full reset",
          advance(&s, 305000, NGC_POWER_ONLINE, 10000) == NGC_STEP_RESET &&
          !s.active && s.current == 0);
}

static void gap_tests(void)
{
    struct ngc_group s = init();
    sample(&s, 0, NGC_POWER_BATTERY, 7500);
    sample(&s, 5000, NGC_POWER_BATTERY, 7500);
    check("Communication loss preserves group and battery time",
          sample(&s, 10000, NGC_POWER_UNKNOWN, 0) == NGC_STEP_UNCHANGED &&
          s.current == 2 && s.battery_ms == 5000);
    check("Unknown gap not credited as battery time",
          sample(&s, 1000000, NGC_POWER_BATTERY, 10000) == NGC_STEP_UNCHANGED &&
          s.battery_ms == 5000);
    check("Excessive gap between battery samples not credited",
          sample(&s, 1010001, NGC_POWER_BATTERY, 10000) == NGC_STEP_UNCHANGED &&
          s.battery_ms == 5000);
    check("Exact permitted sample gap credited",
          sample(&s, 1020001, NGC_POWER_BATTERY, 10000) == NGC_STEP_UNCHANGED &&
          s.battery_ms == 15000);
    sample(&s, 1025001, NGC_POWER_ONLINE, 10000);
    advance(&s, 1320001, NGC_POWER_ONLINE, 10000);
    check("Communication failure near reset discards online streak",
          sample(&s, 1325001, NGC_POWER_UNKNOWN, 10000) == NGC_STEP_UNCHANGED &&
          s.current == 2 && s.online_ms == 0);
    check("Fresh online starts a new reset streak",
          sample(&s, 1330001, NGC_POWER_ONLINE, 10000) == NGC_STEP_UNCHANGED &&
          s.online_ms == 0);
    check("Long online sample gap cannot prove stable power",
          sample(&s, 1630001, NGC_POWER_ONLINE, 10000) == NGC_STEP_UNCHANGED &&
          s.current == 2 && s.online_ms == 0);
    advance(&s, 1925001, NGC_POWER_ONLINE, 10000);
    check("Unrecognised power category interrupts reset",
          sample(&s, 1930001, (enum ngc_power)99, 0) == NGC_STEP_UNCHANGED &&
          s.current == 2 && s.online_ms == 0);
    sample(&s, 1935001, NGC_POWER_ONLINE, 10000);
    check("Full observed recovery after faults resets",
          advance(&s, 2235001, NGC_POWER_ONLINE, 10000) == NGC_STEP_RESET &&
          s.current == 0);
    sample(&s, 2240001, NGC_POWER_BATTERY, 7500);
    check("Backwards monotonic timestamp blocks without reset",
          sample(&s, 2240000, NGC_POWER_ONLINE, 10000) == NGC_STEP_ERROR &&
          s.blocked && s.current == 2);
    check("Blocked state stays blocked even with fresh battery",
          sample(&s, 2245001, NGC_POWER_BATTERY, 0) == NGC_STEP_ERROR &&
          s.current == 2);
}

static void optional_tests(void)
{
    struct ngc_policy p = policy();
    p.count = 1;
    p.rules[0].use_charge = false;
    struct ngc_group s = {0};
    check("Time-only rule ignores even zero measured charge",
          ngc_group_init(&s, &p) &&
          sample(&s, 0, NGC_POWER_BATTERY, 0) == NGC_STEP_UNCHANGED &&
          advance(&s, 60000, NGC_POWER_BATTERY, 0) == NGC_STEP_RAISED);
    p.rules[0].use_time = false;
    p.rules[0].use_charge = true;
    check("Charge-only rule does not trigger on elapsed time",
          ngc_group_init(&s, &p) &&
          sample(&s, 0, NGC_POWER_BATTERY, 10000) == NGC_STEP_UNCHANGED &&
          advance(&s, 60000, NGC_POWER_BATTERY, 10000) == NGC_STEP_UNCHANGED &&
          sample(&s, 65000, NGC_POWER_BATTERY, 9000) == NGC_STEP_RAISED);
    p.rules[0].use_charge = false;
    check("Invalid reinitialisation leaves prior state intact",
          !ngc_group_init(&s, &p) && s.current == 1 && s.active);
    s = init();
    sample(&s, 0, NGC_POWER_BATTERY, 7500);
    sample(&s, 5000, NGC_POWER_ONLINE, 10000);
    advance(&s, 304999, NGC_POWER_ONLINE, 10000);
    check("Battery return at reset boundary wins over inferred reset",
          sample(&s, 305000, NGC_POWER_BATTERY, 9500) == NGC_STEP_UNCHANGED &&
          s.current == 2 && s.active && s.online_ms == 0);
}

static void boundary_tests(void)
{
    struct ngc_policy p = policy();
    p.max_gap_ms = UINT64_MAX;
    p.rules[0].time_ms = 0;
    p.rules[1].time_ms = UINT64_MAX;
    p.rules[2].time_ms = UINT64_MAX;
    struct ngc_group s = {0};
    check("Zero elapsed threshold explicitly allowed", ngc_group_init(&s, &p) &&
          sample(&s, 0, NGC_POWER_BATTERY, 10000) == NGC_STEP_RAISED &&
          s.current == 1);
    check("Maximum monotonic interval handled without wrap",
          sample(&s, UINT64_MAX, NGC_POWER_BATTERY, 10000) == NGC_STEP_RAISED &&
          s.battery_ms == UINT64_MAX && s.current == 6);

    p = (struct ngc_policy) { .count = NGC_MAX_GROUP,
                              .reset_ms = 300000, .max_gap_ms = 10000 };
    for (unsigned i = 0; i < NGC_MAX_GROUP; ++i) {
        p.rules[i] = (struct ngc_rule) {
            .group = i + 1, .use_charge = true,
            .charge_centi = NGC_MAX_GROUP - i - 1
        };
    }
    bool ok = ngc_group_init(&s, &p);
    for (unsigned i = 1; ok && i <= NGC_MAX_GROUP; ++i) {
        ok = sample(&s, i, NGC_POWER_BATTERY, NGC_MAX_GROUP - i) ==
             NGC_STEP_RAISED && s.current == i;
    }
    check("All 255 group boundaries and exact charge thresholds", ok);
}

int main(void)
{
    validation_tests();
    timing_tests();
    freeze_tests();
    gap_tests();
    optional_tests();
    boundary_tests();
    printf("\nGroup controller summary: %u passed, %u failed\n", passed, failed);
    return failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
