/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "status_format.h"

#include <stdio.h>
#include <string.h>

static unsigned passed, failed;
static void check(const char *label, bool ok)
{
    printf("%s: %s\n", label, ok ? "PASS" : "FAIL");
    if (ok) ++passed; else ++failed;
}
static const struct ngc_policy policy = {
    .count = 5, .reset_ms = 300000, .max_gap_ms = 10000,
    .rules = {
        { .group = 1, .use_time = true, .time_ms = 60000, .use_charge = true, .charge_centi = 9000 },
        { .group = 2, .use_time = true, .time_ms = 300000, .use_charge = true, .charge_centi = 7500 },
        { .group = 3, .use_charge = true, .charge_centi = 7000 },
        { .group = 4, .use_time = true, .time_ms = 1500000, .use_charge = true, .charge_centi = 6800 },
        { .group = 255, .use_time = true, .time_ms = 1800000 }
    }
};
static const uint64_t wall = UINT64_C(1704067200);
static char text[NGC_STATUS_TEXT_MAX];
static bool render(const struct ngc_runtime_status *s, enum ngc_mode mode)
{
    return ngc_status_format(s, mode, NGC_TRANSPORT_PLAIN, &policy, wall, text, sizeof text);
}
static bool has(const char *s) { return strstr(text, s) != NULL; }

int main(void)
{
    struct ngc_runtime_status s = { .phase = NGC_CTRL_STARTUP, .running = true,
        .evaluator = { .reset_ms = 300000, .reset_remaining_ms = 300000 } };
    check("Unreconciled startup shows unavailable observation and event",
          render(&s, NGC_MODE_TEST) && has("[TEST]") &&
          has("NUT observation: unavailable") && has("Event: unavailable") &&
          has("Last confirmed group: unavailable") && !has("Desired group (evaluator): 0") &&
          !has("Configured thresholds above desired group") && !has("Estimated time criterion"));
    check("Configured transport is not claimed to be measured security",
          has("Transport configured: PLAIN") && has("Transport observed: unavailable") &&
          has("Battery voltage: unavailable"));
    check("TLS configured before a query does not claim verification",
          ngc_status_format(&s, NGC_MODE_TEST, NGC_TRANSPORT_TLS_REQUIRED, &policy, wall, text, sizeof text) &&
          has("Transport configured: TLS_REQUIRED") && has("Transport observed: unavailable") &&
          !has("peer verified"));
    s = (struct ngc_runtime_status){
        .phase = NGC_CTRL_READY, .running = true, .attempt_known = true,
        .nut = NGC_NUT_OK, .attempt_age_ms = 2123, .sample_fresh = true,
        .last_sample = { .sample = {NGC_POWER_BATTERY, true, 7120}, .published_group = 2, .security = NGC_NUT_SECURITY_PLAIN, .raw_status = "OB OFF" },
        .file_group_known = true, .file_group = 2,
        .confirmed_group_known = true, .confirmed_group = 2,
        .evaluator = {
            .observation = NGC_STATUS_FRESH, .state_known = true, .event_active = true,
            .power = NGC_POWER_BATTERY, .current_group = 2, .battery_ms = 951000,
            .reset_ms = 300000, .reset_remaining_ms = 300000, .battery_advancing = true,
            .next_group = 3, .next_time_group = 4, .next_time_ms = 1500000,
            .time_remaining_ms = 549000, .next_charge_group = 3, .next_charge_centi = 7000
        }
    };
    check("Fresh battery observation shows fixed-point charge and attempt age",
          render(&s, NGC_MODE_LIVE) && has("[LIVE]") && has("UPS power: battery") &&
          has("Battery charge: 71.20%") && has("Last NUT attempt age: 0:00:02.123"));
    s.voltage = (struct ngc_nut_voltage){ NGC_NUT_SECURITY_PLAIN, "27.30" };
    s.voltage_age_ms = 3456;
    check("Independent measured voltage displays exact value and age",
          render(&s, NGC_MODE_LIVE) && has("Battery voltage: 27.30 V") &&
          has("Battery voltage age: 0:00:03.456"));
    s.voltage.security = NGC_NUT_SECURITY_TLS_VERIFIED;
    check("Voltage transport mismatch refused", !render(&s, NGC_MODE_LIVE));
    s.voltage.security = NGC_NUT_SECURITY_PLAIN;
    s.voltage.value[0] = 27;
    check("Voltage terminal control character refused", !render(&s, NGC_MODE_LIVE));
    s.voltage.value[0] = '2';
    s.sample_fresh = false;
    check("Stale mandatory sample cannot render fresh diagnostic voltage", !render(&s, NGC_MODE_LIVE));
    s.sample_fresh = true;
    s.voltage = (struct ngc_nut_voltage){0};
    s.voltage_age_ms = 0;
    if (!render(&s, NGC_MODE_LIVE)) return 2;
    check("Restored active event has no inferred start or age",
          render(&s, NGC_MODE_TEST) && has("Event first observed: unavailable") &&
          has("Event age (elapsed; not battery time): unavailable"));
    s.event_age_known = true;
    s.event_start_utc_s = UINT64_C(1704067200);
    s.event_age_ms = 1234567;
    check("Observed event start is explicit UTC and age distinct from battery counters",
          render(&s, NGC_MODE_TEST) && has("Event first observed: 2024-01-01 00:00:00 UTC") &&
          has("Event age (elapsed; not battery time): 0:20:34.567") &&
          has("Accumulated battery time: 0:15:51.000"));
    s.event_start_utc_s = 0;
    check("Unavailable wall clock does not obscure known monotonic event age",
          render(&s, NGC_MODE_TEST) && has("Event first observed: unavailable") &&
          has("Event age (elapsed; not battery time): 0:20:34.567"));
    s.event_age_ms = 1;
    check("Event age shorter than observed battery time is refused", !render(&s, NGC_MODE_TEST));
    s.event_age_ms = 1234567;
    s.evaluator.event_active = false;
    check("Idle event cannot claim a start timestamp", !render(&s, NGC_MODE_TEST));
    s.evaluator.event_active = true;
    s.event_age_known = false;
    s.event_age_ms = 0;
    if (!render(&s, NGC_MODE_LIVE)) return 2;
    check("Fresh raw NUT tokens are separate from interpreted power", has("NUT raw status: OB OFF"));
    s.last_sample.raw_status[0] = 27;
    check("Renderer rejects raw terminal control characters",
          !render(&s, NGC_MODE_LIVE));
    s.last_sample.raw_status[0] = 'O';
    if (!render(&s, NGC_MODE_LIVE)) return 2;
    check("Observed battery time and next independent thresholds",
          has("Accumulated battery time: 0:15:51.000 (observed; advancing conditionally)") &&
          has("Next configured group: 3") && has("Next time criterion (group 4)") &&
          has("Remaining battery time: 0:09:09.000 (conditional)") &&
          has("Next charge criterion (group 3): <= 70.00%"));
    check("All higher configured rules display distinct charge-only, OR and time-only criteria",
          has("Configured thresholds above desired group:") &&
          has("\n  Group 3: charge <= 70.00%\n") &&
          has("\n  Group 4: battery time >= 0:25:00.000 OR charge <= 68.00%\n") &&
          has("\n  Group 255: battery time >= 0:30:00.000\n") &&
          !has("\n  Group 1:") && !has("\n  Group 2:"));
    check("Next time estimate uses observed remaining time and explicit conditional UTC",
          has("Estimated time criterion: 2024-01-01 00:09:09 UTC (conditional; continuous battery, charge may trigger earlier)"));
    s.evaluator.battery_ms += 1;
    s.evaluator.time_remaining_ms -= 1;
    check("Fractional remaining milliseconds round the time estimate upward",
          render(&s, NGC_MODE_TEST) &&
          has("Estimated time criterion: 2024-01-01 00:09:09 UTC") &&
          has("Remaining battery time: 0:09:08.999"));
    s.evaluator.battery_ms -= 1;
    s.evaluator.time_remaining_ms += 1;
    check("Missing civil clock keeps the rule list but suppresses estimate",
          ngc_status_format(&s, NGC_MODE_TEST, NGC_TRANSPORT_PLAIN, &policy, 0, text, sizeof text) &&
          has("Estimated time criterion: unavailable") && has("Group 255: battery time"));
    check("UTC overflow suppresses estimate without losing status",
          ngc_status_format(&s, NGC_MODE_TEST, NGC_TRANSPORT_PLAIN, &policy, NGC_EVENT_UTC_MAX, text, sizeof text) &&
          has("Estimated time criterion: unavailable"));
    struct ngc_policy changed = policy;
    changed.rules[3].time_ms++;
    check("Mismatching derived thresholds are rejected",
          !ngc_status_format(&s, NGC_MODE_TEST, NGC_TRANSPORT_PLAIN, &changed, wall, text, sizeof text));
    changed = policy;
    changed.rules[4].group = 4;
    check("Invalid policy is refused",
          !ngc_status_format(&s, NGC_MODE_TEST, NGC_TRANSPORT_PLAIN, &changed, wall, text, sizeof text));
    if (!render(&s, NGC_MODE_LIVE)) return 2;
    check("Fresh PLAIN is explicitly observed as unencrypted",
          has("Transport observed: PLAIN (unencrypted; last fresh query)"));
    check("TLS configured cannot report a plaintext sample",
          !ngc_status_format(&s, NGC_MODE_TEST, NGC_TRANSPORT_TLS_REQUIRED, &policy, wall, text, sizeof text));
    s.last_sample.security = NGC_NUT_SECURITY_TLS_VERIFIED;
    check("Fresh verified TLS evidence is rendered separately from configuration",
          ngc_status_format(&s, NGC_MODE_TEST, NGC_TRANSPORT_TLS_REQUIRED, &policy, wall, text, sizeof text) &&
          has("Transport configured: TLS_REQUIRED") &&
          has("Transport observed: TLS (peer verified; last fresh query)"));
    s.sample_fresh = false;
    check("Stale verified TLS is not claimed as current security",
          ngc_status_format(&s, NGC_MODE_TEST, NGC_TRANSPORT_TLS_REQUIRED, &policy, wall, text, sizeof text) &&
          has("Transport observed: unavailable") && !has("peer verified") &&
          has("NUT raw status: unavailable") && !has("OB OFF"));
    s.sample_fresh = true;
    s.last_sample.security = NGC_NUT_SECURITY_UNKNOWN;
    check("Successful query without measured security refused",
          !ngc_status_format(&s, NGC_MODE_TEST, NGC_TRANSPORT_TLS_REQUIRED, &policy, wall, text, sizeof text));
    s.last_sample.security = NGC_NUT_SECURITY_PLAIN;
    if (!render(&s, NGC_MODE_LIVE)) return 2;
    check("All four group roles are labelled separately",
          has("Desired group (evaluator): 2") && has("Last known file group: 2") &&
          has("Observed NUT group: 2") && has("Last confirmed group: 2"));
    s.phase = NGC_CTRL_READBACK;
    s.file_group = 3;
    s.evaluator.current_group = 3;
    s.evaluator.next_group = 4;
    s.evaluator.next_charge_group = 4;
    s.evaluator.next_charge_centi = 6800;
    check("Readback distinguishes candidate from NUT and freezes display",
          render(&s, NGC_MODE_TEST) && has("awaiting read-back") &&
          has("Desired group (evaluator): 3") && has("Last known file group: 3") &&
          has("Observed NUT group: 2") && has("Last confirmed group: 2") &&
          !has("advancing conditionally") && has("(not counting down)") &&
          !has("\n  Group 3:") && has("\n  Group 4:") &&
          has("Estimated time criterion: unavailable"));
    s.phase = NGC_CTRL_READY;
    s.sample_fresh = false;
    s.evaluator.observation = NGC_STATUS_STALE;
    check("Stale observation never displays charge or advertised group as current",
          render(&s, NGC_MODE_TEST) && has("NUT observation: not current") &&
          has("Battery charge: unavailable") && has("Observed NUT group: unavailable") &&
          has("Evaluator observation: stale") && !has("advancing conditionally") &&
          has("Estimated time criterion: unavailable") && has("\n  Group 4:"));
    s.nut = NGC_NUT_TIMEOUT;
    check("Failed query cannot retain verified transport evidence",
          !render(&s, NGC_MODE_TEST));
    s.last_sample.security = NGC_NUT_SECURITY_UNKNOWN;
    memset(s.last_sample.raw_status, 0, sizeof s.last_sample.raw_status);
    check("Timeout explicitly reported with last confirmed group retained",
          render(&s, NGC_MODE_TEST) && has("NUT observation: timeout") &&
          has("Last confirmed group: 2") && !has("71.20%") && has("Transport observed: unavailable"));
    s.nut = NGC_NUT_ERROR;
    check("Failed query distinguished from timeout",
          render(&s, NGC_MODE_TEST) && has("NUT observation: failed") && !has("timeout"));
    s.nut = NGC_NUT_OK;
    s.last_sample.security = NGC_NUT_SECURITY_PLAIN;
    s.sample_fresh = true;
    s.last_sample.sample.power = NGC_POWER_UNKNOWN;
    strcpy(s.last_sample.raw_status, "OL OB");
    s.last_sample.sample.charge_valid = false;
    s.evaluator.observation = NGC_STATUS_UNKNOWN;
    check("Ambiguous power and missing charge are distinct from zero",
          render(&s, NGC_MODE_TEST) && has("UPS power: unknown") &&
          has("Battery charge: unavailable") && !has("advancing conditionally"));
    s.last_sample.sample.power = NGC_POWER_ONLINE;
    memset(s.last_sample.raw_status, 0, sizeof s.last_sample.raw_status);
    strcpy(s.last_sample.raw_status, "OL");
    s.evaluator.observation = NGC_STATUS_FRESH;
    s.evaluator.battery_advancing = false;
    s.evaluator.recovery_advancing = true;
    s.evaluator.online_ms = 125000;
    s.evaluator.reset_remaining_ms = 175000;
    check("Mains recovery shows observed reset countdown and frozen battery time",
          render(&s, NGC_MODE_TEST) && has("UPS power: mains") &&
          has("Accumulated battery time: 0:15:51.000 (frozen)") &&
          has("Stable mains time: 0:02:05.000 (observed; advancing conditionally)") &&
          has("Reset remaining: 0:02:55.000 (conditional)") &&
          has("Estimated time criterion: unavailable"));
    s.running = false;
    s.sample_fresh = false;
    s.phase = NGC_CTRL_BLOCKED;
    s.fault = NGC_CTRL_RECONCILE;
    s.file_group_known = false;
    s.confirmed_group_known = false;
    check("Blocked controller reports fault and no current NUT or advancing values",
          render(&s, NGC_MODE_LIVE) && has("blocked (not running)") &&
          has("Fault: reconciliation mismatch") && has("Last confirmed group: unavailable") &&
          !has("advancing conditionally"));
    s.evaluator.next_group = s.evaluator.next_time_group = s.evaluator.next_charge_group = 0;
    s.evaluator.next_time_ms = s.evaluator.time_remaining_ms = s.evaluator.next_charge_centi = 0;
    s.evaluator.current_group = 255;
    s.evaluator.battery_ms = UINT64_MAX;
    check("Highest group and maximum duration format without wrap",
          render(&s, NGC_MODE_TEST) && has("Next group: none") &&
          has("5124095576030:25:51.615"));
    check("Missing criteria not shown as zero thresholds",
          !has("Next charge criterion") && !has("Next time criterion") &&
          !has("Estimated time criterion") && !has("Configured thresholds above desired group"));
    char tiny[8] = "keep";
    check("Insufficient capacity leaves caller buffer unchanged",
          !ngc_status_format(&s, NGC_MODE_TEST, NGC_TRANSPORT_PLAIN, &policy, wall, tiny, sizeof tiny) &&
          !strcmp(tiny, "keep"));
    check("Invalid input and unsupported transport rejected",
          !ngc_status_format(NULL, NGC_MODE_TEST, NGC_TRANSPORT_PLAIN, &policy, wall, tiny, sizeof tiny) &&
          !ngc_status_format(&s, NGC_MODE_TEST, (enum ngc_transport)2, &policy, wall, text, sizeof text) &&
          !ngc_status_format(&s, (enum ngc_mode)2, NGC_TRANSPORT_PLAIN, &policy, wall, text, sizeof text));
    s.sample_fresh = true;
    check("Contradictory stopped freshness refused",
          !render(&s, NGC_MODE_TEST));
    struct ngc_policy dense = { .count = NGC_MAX_GROUP, .reset_ms = 1000, .max_gap_ms = 1000 };
    for (unsigned i = 0; i < NGC_MAX_GROUP; ++i)
        dense.rules[i] = (struct ngc_rule){ .group = i + 1u, .use_time = true,
            .time_ms = UINT64_MAX, .use_charge = true, .charge_centi = NGC_CHARGE_FULL };
    struct ngc_runtime_status idle = { .phase = NGC_CTRL_READY, .running = true,
        .evaluator = { .state_known = true, .reset_ms = 1000, .reset_remaining_ms = 1000,
            .next_group = 1, .next_time_group = 1, .next_time_ms = UINT64_MAX,
            .time_remaining_ms = UINT64_MAX, .next_charge_group = 1,
            .next_charge_centi = NGC_CHARGE_FULL } };
    bool dense_ok = ngc_status_format(&idle, NGC_MODE_TEST, NGC_TRANSPORT_PLAIN, &dense, wall,
                                       text, sizeof text);
    unsigned lines = 0;
    for (const char *p = text; (p = strstr(p, "\n  Group ")) != NULL; ++p) ++lines;
    check("All 255 rules fit the bounded output, including maximum durations",
          dense_ok && lines == 255 && has("Group 255: battery time >= 5124095576030:25:51.615 OR charge <= 100.00%") &&
          has("Estimated time criterion: unavailable"));
    struct ngc_policy charge_only = { .count = 1, .reset_ms = 1000, .max_gap_ms = 1000,
        .rules = {{ .group = 7, .use_charge = true, .charge_centi = 0 }} };
    idle.evaluator.next_group = idle.evaluator.next_charge_group = 7;
    idle.evaluator.next_time_group = idle.evaluator.next_charge_centi = 0;
    idle.evaluator.next_time_ms = idle.evaluator.time_remaining_ms = 0;
    check("Zero charge threshold is real, charge-only policy has no fictional time estimate",
          ngc_status_format(&idle, NGC_MODE_TEST, NGC_TRANSPORT_PLAIN, &charge_only, wall, text, sizeof text) &&
          has("Group 7: charge <= 0.00%") && !has("Estimated time criterion") &&
          !has("battery time >="));
    printf("Status format summary: %u passed, %u failed\n", passed, failed);
    return failed != 0;
}
