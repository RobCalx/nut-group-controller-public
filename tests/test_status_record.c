/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "status_record.h"
#include "record_bytes.h"

#include <stdio.h>
#include <string.h>

static unsigned passed, failed;
static void check(const char *label, bool ok)
{
    printf("%s: %s\n", label, ok ? "PASS" : "FAIL");
    if (ok) ++passed; else ++failed;
}

int main(void)
{
    const char cfg_text[] = "MODE=TEST\nNUT_SERVER=localhost\nPHYSICAL_UPS=zinto\n"
                           "CONTROL_UPS=control-test\nINTERVAL=5\nGROUP 1 900 75\n"
                           "GROUP 2 960 72\nGROUP 3 1200 70\n";
    struct ngc_config cfg;
    if (!ngc_config_parse(cfg_text, sizeof cfg_text - 1, &cfg, NULL)) return 2;
    struct ngc_group g;
    struct ngc_status_record r = { .captured_ms = 1000000, .pid = 1234, .start_ticks = 5678 };
    struct ngc_runtime_status *s = &r.status;
    if (!ngc_group_init(&g, &cfg.policy)) return 2;
    s->phase = NGC_CTRL_STARTUP;
    s->running = true;
    s->file_group_known = true;
    if (!ngc_status_project(&g, r.captured_ms, &s->evaluator)) return 2;
    unsigned char b[NGC_STATUS_RECORD_SIZE], original[NGC_STATUS_RECORD_SIZE];
    struct ngc_status_record out;
    check("Unreconciled startup round-trips with no invented observation",
          ngc_status_record_encode(&cfg, &r, b, sizeof b) &&
          ngc_status_record_decode(&cfg, b, sizeof b, r.captured_ms, &out) == NGC_STATUS_RECORD_OK &&
          out.pid == 1234 && out.start_ticks == 5678 && !out.status.attempt_known &&
          !out.status.confirmed_group_known && !out.status.evaluator.state_known);
    s->event_age_known = true;
    check("Unreconciled evaluator cannot claim an observed event",
          !ngc_status_record_encode(&cfg, &r, b, sizeof b));
    s->event_age_known = false;
    if (ngc_group_step(&g, 995000, (struct ngc_sample){ NGC_POWER_BATTERY, true, 7200 }) != NGC_STEP_RAISED)
        return 2;
    if (!ngc_status_project(&g, r.captured_ms, &s->evaluator)) return 2;
    s->phase = NGC_CTRL_READY;
    s->attempt_known = true;
    s->nut = NGC_NUT_OK;
    s->attempt_age_ms = 5000;
    s->sample_fresh = true;
    s->last_sample = (struct ngc_nut_snapshot){ { NGC_POWER_BATTERY, true, 7200 }, 2, NGC_NUT_SECURITY_PLAIN, "OB LB" };
    s->file_group = 2;
    s->confirmed_group_known = true;
    s->confirmed_group = 2;
    check("Active group and all identities round-trip",
          ngc_status_record_encode(&cfg, &r, b, sizeof b) &&
          ngc_status_record_decode(&cfg, b, sizeof b, r.captured_ms, &out) == NGC_STATUS_RECORD_OK &&
          out.status.evaluator.current_group == 2 && out.status.last_sample.published_group == 2 &&
          out.status.confirmed_group == 2 && out.status.last_sample.sample.charge_centi == 7200 &&
          out.status.sample_fresh && out.status.evaluator.next_time_group == 3 &&
          out.status.last_sample.security == NGC_NUT_SECURITY_PLAIN &&
          !strcmp(out.status.last_sample.raw_status, "OB LB"));
    struct ngc_config tls = cfg;
    tls.transport = NGC_TRANSPORT_TLS_REQUIRED;
    strcpy(tls.certpath, "/etc/nut/client-db");
    unsigned char secure[NGC_STATUS_RECORD_TLS_SIZE] = {0}, secure_original[sizeof secure];
    check("TLS configuration alone cannot encode plaintext evidence",
          !ngc_status_record_encode(&tls, &r, secure, sizeof secure));
    s->last_sample.security = NGC_NUT_SECURITY_UNKNOWN;
    check("Successful observation without measured transport refused",
          !ngc_status_record_encode(&tls, &r, secure, sizeof secure) &&
          !ngc_status_record_encode(&cfg, &r, b, sizeof b));
    s->last_sample.security = NGC_NUT_SECURITY_TLS_VERIFIED;
    check("Verified TLS evidence cannot be encoded with PLAIN configuration",
          !ngc_status_record_encode(&cfg, &r, b, sizeof b));
    check("PLAIN v9 and TLS v10 include diagnostic event age",
          ngc_status_record_size(&cfg) == 4296u &&
          ngc_status_record_size(&tls) == 4553u &&
          ngc_status_record_size(NULL) == 0 &&
          ngc_status_record_encode(&tls, &r, secure, sizeof secure) &&
          ngc_record_get(secure + 8, 4) == 10 &&
          ngc_record_get(secure + 12, 4) == sizeof secure);
    check("TLS diagnostic round trip preserves active observation",
          ngc_status_record_decode(&tls, secure, sizeof secure, r.captured_ms, &out) == NGC_STATUS_RECORD_OK &&
          out.status.evaluator.current_group == 2 && out.status.sample_fresh &&
          out.status.last_sample.published_group == 2 && out.status.confirmed_group == 2 &&
          out.status.last_sample.security == NGC_NUT_SECURITY_TLS_VERIFIED &&
          !strcmp(out.status.last_sample.raw_status, "OB LB"));
    s->voltage = (struct ngc_nut_voltage){ NGC_NUT_SECURITY_TLS_VERIFIED, "27.30" };
    s->voltage_age_ms = 2500;
    check("Verified voltage and its independent age round-trip",
          ngc_status_record_encode(&tls, &r, secure, sizeof secure) &&
          ngc_status_record_decode(&tls, secure, sizeof secure, r.captured_ms + 100, &out) == NGC_STATUS_RECORD_OK &&
          out.status.voltage.security == NGC_NUT_SECURITY_TLS_VERIFIED &&
          !strcmp(out.status.voltage.value, "27.30") && out.status.voltage_age_ms == 2600 &&
          out.status.attempt_age_ms == 5100);
    s->voltage.security = NGC_NUT_SECURITY_PLAIN;
    check("Voltage security cannot claim a different transport",
          !ngc_status_record_encode(&tls, &r, secure, sizeof secure));
    s->voltage.security = NGC_NUT_SECURITY_TLS_VERIFIED;
    s->voltage_age_ms = 2u * ngc_voltage_period_ms(&tls);
    check("Voltage age expires independently while mandatory sample remains fresh",
          ngc_status_record_encode(&tls, &r, secure, sizeof secure) &&
          ngc_status_record_decode(&tls, secure, sizeof secure, r.captured_ms, &out) == NGC_STATUS_RECORD_OK &&
          !strcmp(out.status.voltage.value, "27.30") &&
          ngc_status_record_decode(&tls, secure, sizeof secure, r.captured_ms + 1, &out) == NGC_STATUS_RECORD_OK &&
          out.status.sample_fresh && out.status.voltage.security == NGC_NUT_SECURITY_UNKNOWN &&
          !out.status.voltage.value[0] && out.status.voltage_age_ms == 0);
    ++s->voltage_age_ms;
    check("Expired voltage cannot be encoded as fresh",
          !ngc_status_record_encode(&tls, &r, secure, sizeof secure));
    s->voltage_age_ms = 2500;
    check("Mandatory sample expiry hides even a young voltage",
          ngc_status_record_encode(&tls, &r, secure, sizeof secure) &&
          ngc_status_record_decode(&tls, secure, sizeof secure, r.captured_ms + tls.policy.max_gap_ms, &out) == NGC_STATUS_RECORD_OK &&
          !out.status.sample_fresh && out.status.voltage.security == NGC_NUT_SECURITY_UNKNOWN);
    s->voltage.value[10] = 'X';
    check("Voltage noncanonical padding refused", !ngc_status_record_encode(&tls, &r, secure, sizeof secure));
    s->voltage.value[10] = 0;
    check("Corrupt voltage syntax refused despite valid checksum",
          ngc_status_record_encode(&tls, &r, secure, sizeof secure) &&
          (secure[sizeof secure - 4u - NGC_NUT_VOLTAGE_CAPACITY - NGC_STATUS_EVENT_BYTES] = '!', true) &&
          (ngc_record_put(secure + sizeof secure - 4, ngc_record_crc32(secure, sizeof secure - 4), 4), true) &&
          ngc_status_record_decode(&tls, secure, sizeof secure, r.captured_ms, &out) == NGC_STATUS_RECORD_INVALID);
    s->voltage = (struct ngc_nut_voltage){0};
    check("Unavailable voltage must have zero age", !ngc_status_record_encode(&tls, &r, secure, sizeof secure));
    s->voltage_age_ms = 0;
    if (!ngc_status_record_encode(&tls, &r, secure, sizeof secure)) return 2;
    s->event_age_known = true;
    s->event_start_utc_s = UINT64_C(1704067200);
    s->event_age_ms = 10000;
    check("Event start and independent elapsed age round-trip without changing battery time",
          ngc_status_record_encode(&tls, &r, secure, sizeof secure) &&
          ngc_status_record_decode(&tls, secure, sizeof secure, r.captured_ms + 100, &out) == NGC_STATUS_RECORD_OK &&
          out.status.event_age_known && out.status.event_start_utc_s == s->event_start_utc_s &&
          out.status.event_age_ms == 10100 && out.status.evaluator.battery_ms == s->evaluator.battery_ms);
    check("Event age advances through observation staleness without crediting battery time",
          ngc_status_record_decode(&tls, secure, sizeof secure, r.captured_ms + tls.policy.max_gap_ms, &out) == NGC_STATUS_RECORD_OK &&
          !out.status.sample_fresh && out.status.event_age_ms == 10000 + tls.policy.max_gap_ms &&
          out.status.evaluator.battery_ms == s->evaluator.battery_ms);
    s->event_start_utc_s = 0;
    check("Monotonic age remains known with unavailable civil timestamp",
          ngc_status_record_encode(&tls, &r, secure, sizeof secure) &&
          ngc_status_record_decode(&tls, secure, sizeof secure, r.captured_ms, &out) == NGC_STATUS_RECORD_OK &&
          out.status.event_age_known && !out.status.event_start_utc_s && out.status.event_age_ms == 10000);
    s->event_start_utc_s = NGC_EVENT_UTC_MAX + 1u;
    check("Impossible UTC timestamp refused", !ngc_status_record_encode(&tls, &r, secure, sizeof secure));
    s->event_start_utc_s = UINT64_C(1704067200);
    s->event_age_ms = r.captured_ms + 1;
    check("Event age before boot refused", !ngc_status_record_encode(&tls, &r, secure, sizeof secure));
    s->event_age_ms = 10000;
    s->event_age_known = false;
    check("Unknown event start cannot have a timestamp or age",
          !ngc_status_record_encode(&tls, &r, secure, sizeof secure));
    s->event_age_known = true;
    s->running = false;
    s->sample_fresh = false;
    s->evaluator.battery_advancing = false;
    check("Stopped snapshot event age stays at capture",
          ngc_status_record_encode(&tls, &r, secure, sizeof secure) &&
          ngc_status_record_decode(&tls, secure, sizeof secure, r.captured_ms + 100, &out) == NGC_STATUS_RECORD_OK &&
          out.status.event_age_ms == 10000);
    s->running = true;
    s->sample_fresh = true;
    s->evaluator.battery_advancing = true;
    if (!ngc_status_record_encode(&tls, &r, secure, sizeof secure)) return 2;
    ngc_record_put(secure + sizeof secure - 4u - NGC_STATUS_EVENT_BYTES, 2, 8);
    ngc_record_put(secure + sizeof secure - 4, ngc_record_crc32(secure, sizeof secure - 4), 4);
    check("Noncanonical event age flag refused despite valid CRC",
          ngc_status_record_decode(&tls, secure, sizeof secure, r.captured_ms, &out) == NGC_STATUS_RECORD_INVALID);
    s->event_age_known = false;
    s->event_start_utc_s = 0;
    s->event_age_ms = 0;
    if (!ngc_status_record_encode(&tls, &r, secure, sizeof secure)) return 2;
    memcpy(secure_original, secure, sizeof secure);
    unsigned char preserved[sizeof out];
    memcpy(preserved, &out, sizeof out);
    check("TLS and PLAIN snapshots cannot be interchanged",
          ngc_status_record_decode(&cfg, secure, sizeof secure, r.captured_ms, &out) == NGC_STATUS_RECORD_MISMATCH &&
          ngc_status_record_decode(&tls, b, sizeof b, r.captured_ms, &out) == NGC_STATUS_RECORD_MISMATCH &&
          memcmp(preserved, &out, sizeof out) == 0);
    struct ngc_config tls_changed = tls;
    strcpy(tls_changed.certpath, "/etc/nut/other-db");
    check("Changed TLS trust directory rejects snapshot",
          ngc_status_record_decode(&tls_changed, secure, sizeof secure, r.captured_ms, &out) == NGC_STATUS_RECORD_MISMATCH);
    tls_changed = tls; strcpy(tls_changed.server, "other.example.net");
    check("Changed TLS peer rejects snapshot",
          ngc_status_record_decode(&tls_changed, secure, sizeof secure, r.captured_ms, &out) == NGC_STATUS_RECORD_MISMATCH);
    tls_changed = tls; tls_changed.mode = NGC_MODE_LIVE;
    check("TLS TEST and LIVE snapshot identities differ",
          ngc_status_record_decode(&tls_changed, secure, sizeof secure, r.captured_ms, &out) == NGC_STATUS_RECORD_MISMATCH &&
          ngc_status_record_encode(&tls_changed, &r, secure, sizeof secure) &&
          ngc_status_record_decode(&tls_changed, secure, sizeof secure, r.captured_ms, &out) == NGC_STATUS_RECORD_OK &&
          ngc_status_record_decode(&tls, secure, sizeof secure, r.captured_ms, &out) == NGC_STATUS_RECORD_MISMATCH);
    memcpy(secure, secure_original, sizeof secure);
    tls_changed = tls; tls_changed.ignore_off_status = !tls.ignore_off_status;
    check("TLS status binds the explicit OFF policy",
          ngc_status_record_decode(&tls_changed, secure, sizeof secure, r.captured_ms, &out) == NGC_STATUS_RECORD_MISMATCH);
    check("TLS refuses wrong capacity without changing output",
          !ngc_status_record_encode(&tls, &r, secure, sizeof b) &&
          !memcmp(secure, secure_original, sizeof secure) &&
          ngc_status_record_decode(&tls, secure, sizeof secure - 1, r.captured_ms, &out) == NGC_STATUS_RECORD_INVALID);
    bool tls_corruption_ok = true;
    for (size_t i = 0; i < sizeof secure; ++i) {
        secure[i] ^= 1u;
        if (ngc_status_record_decode(&tls, secure, sizeof secure, r.captured_ms, &out) != NGC_STATUS_RECORD_INVALID)
            tls_corruption_ok = false;
        secure[i] ^= 1u;
    }
    check("TLS snapshot checksum covers every byte", tls_corruption_ok);
    ngc_record_put(secure + 8, 1, 4);
    ngc_record_put(secure + sizeof secure - 4, ngc_record_crc32(secure, sizeof secure - 4), 4);
    check("TLS snapshot refuses wrong version despite valid checksum",
          ngc_status_record_decode(&tls, secure, sizeof secure, r.captured_ms, &out) == NGC_STATUS_RECORD_INVALID);
    memcpy(secure, secure_original, sizeof secure);
    ngc_record_put(secure + sizeof secure - 12 - NGC_NUT_STATUS_CAPACITY - NGC_STATUS_VOLTAGE_BYTES - NGC_STATUS_EVENT_BYTES, NGC_NUT_SECURITY_PLAIN, 8);
    ngc_record_put(secure + sizeof secure - 4, ngc_record_crc32(secure, sizeof secure - 4), 4);
    check("Inconsistent transport evidence rejected despite valid checksum",
          ngc_status_record_decode(&tls, secure, sizeof secure, r.captured_ms, &out) == NGC_STATUS_RECORD_INVALID);
    memcpy(secure, secure_original, sizeof secure);
    size_t raw_off = sizeof secure - 4u - NGC_NUT_STATUS_CAPACITY - NGC_STATUS_VOLTAGE_BYTES - NGC_STATUS_EVENT_BYTES;
    secure[raw_off + 1u] = 'L'; /* OL contradicts the captured battery power. */
    secure[raw_off] = 'O';
    ngc_record_put(secure + sizeof secure - 4, ngc_record_crc32(secure, sizeof secure - 4), 4);
    check("Raw status contradicting captured power refused despite valid checksum",
          ngc_status_record_decode(&tls, secure, sizeof secure, r.captured_ms, &out) == NGC_STATUS_RECORD_INVALID);
    memcpy(secure, secure_original, sizeof secure);
    secure[raw_off + 9u] = 'X'; /* nonzero bytes after the terminator */
    ngc_record_put(secure + sizeof secure - 4, ngc_record_crc32(secure, sizeof secure - 4), 4);
    check("Noncanonical raw status padding refused despite valid checksum",
          ngc_status_record_decode(&tls, secure, sizeof secure, r.captured_ms, &out) == NGC_STATUS_RECORD_INVALID);
    memcpy(secure, secure_original, sizeof secure);
    secure[raw_off] = 27; /* terminal control character */
    ngc_record_put(secure + sizeof secure - 4, ngc_record_crc32(secure, sizeof secure - 4), 4);
    check("Diagnostic control character refused despite valid checksum",
          ngc_status_record_decode(&tls, secure, sizeof secure, r.captured_ms, &out) == NGC_STATUS_RECORD_INVALID);
    memcpy(secure, secure_original, sizeof secure);
    struct ngc_group tls_restored;
    check("TLS snapshot cannot become durable state and ages without advancing",
          ngc_state_restore(&tls, secure, sizeof secure, &tls_restored) == NGC_STATE_INVALID &&
          ngc_status_record_decode(&tls, secure, sizeof secure,
                                   r.captured_ms + tls.policy.max_gap_ms, &out) == NGC_STATUS_RECORD_OK &&
          !out.status.sample_fresh && !out.status.evaluator.battery_advancing &&
          out.status.evaluator.battery_ms == s->evaluator.battery_ms);
    s->last_sample.security = NGC_NUT_SECURITY_PLAIN;
    memcpy(original, b, sizeof b);
    check("Read time updates observation ages but not counters",
          ngc_status_record_decode(&cfg, b, sizeof b, r.captured_ms + 2000, &out) == NGC_STATUS_RECORD_OK &&
          out.captured_ms == r.captured_ms && out.status.attempt_age_ms == 7000 &&
          out.status.evaluator.age_ms == 7000 &&
          out.status.evaluator.battery_ms == s->evaluator.battery_ms &&
          out.status.evaluator.time_remaining_ms == s->evaluator.time_remaining_ms);
    const uint64_t gap = cfg.policy.max_gap_ms;
    check("Exact observation freshness boundary retained",
          ngc_status_record_decode(&cfg, b, sizeof b, r.captured_ms + gap - 5000, &out) == NGC_STATUS_RECORD_OK &&
          out.status.sample_fresh && out.status.evaluator.battery_advancing);
    check("One millisecond beyond sample freshness freezes display",
          ngc_status_record_decode(&cfg, b, sizeof b, r.captured_ms + gap - 4999, &out) == NGC_STATUS_RECORD_OK &&
          !out.status.sample_fresh && out.status.evaluator.observation == NGC_STATUS_STALE &&
          !out.status.evaluator.battery_advancing && out.status.confirmed_group == 2);
    unsigned char before[sizeof out];
    memcpy(before, &out, sizeof out);
    check("Expired snapshot and future capture refused without replacing output",
          ngc_status_record_decode(&cfg, b, sizeof b, r.captured_ms + gap + 1, &out) == NGC_STATUS_RECORD_STALE &&
          ngc_status_record_decode(&cfg, b, sizeof b, r.captured_ms - 1, &out) == NGC_STATUS_RECORD_INVALID &&
          memcmp(before, &out, sizeof out) == 0);
    struct ngc_config changed = cfg;
    changed.mode = NGC_MODE_LIVE;
    check("TEST record cannot be read as LIVE",
          ngc_status_record_decode(&changed, b, sizeof b, r.captured_ms, &out) == NGC_STATUS_RECORD_MISMATCH);
    changed = cfg; changed.ignore_off_status = !cfg.ignore_off_status;
    check("OFF policy contributes to exact configuration identity",
          ngc_status_record_decode(&changed, b, sizeof b, r.captured_ms, &out) == NGC_STATUS_RECORD_MISMATCH);
    changed = cfg; changed.policy.rules[2].charge_centi = 6900;
    check("Changed charge threshold rejects old snapshot",
          ngc_status_record_decode(&changed, b, sizeof b, r.captured_ms, &out) == NGC_STATUS_RECORD_MISMATCH);
    changed = cfg; changed.interval_s++;
    check("Changed polling interval rejects old snapshot",
          ngc_status_record_decode(&changed, b, sizeof b, r.captured_ms, &out) == NGC_STATUS_RECORD_MISMATCH);
    changed = cfg; strcpy(changed.physical_ups, "other");
    check("Changed physical device rejects old snapshot",
          ngc_status_record_decode(&changed, b, sizeof b, r.captured_ms, &out) == NGC_STATUS_RECORD_MISMATCH);
    bool corruption_ok = true;
    for (size_t i = 0; i < sizeof b; ++i) {
        b[i] ^= 1u;
        if (ngc_status_record_decode(&cfg, b, sizeof b, r.captured_ms, &out) != NGC_STATUS_RECORD_INVALID)
            corruption_ok = false;
        b[i] ^= 1u;
    }
    check("All single byte corruptions detected", corruption_ok);
    check("Truncated or oversized record rejected",
          ngc_status_record_decode(&cfg, b, sizeof b - 1, r.captured_ms, &out) == NGC_STATUS_RECORD_INVALID &&
          ngc_status_record_decode(&cfg, b, sizeof b + 1, r.captured_ms, &out) == NGC_STATUS_RECORD_INVALID);
    unsigned char previous_voltage[4272u];
    memcpy(previous_voltage, b, sizeof previous_voltage - 4u);
    ngc_record_put(previous_voltage + 8, 7, 4);
    ngc_record_put(previous_voltage + 12, sizeof previous_voltage, 4);
    ngc_record_put(previous_voltage + sizeof previous_voltage - 4, ngc_record_crc32(previous_voltage, sizeof previous_voltage - 4), 4);
    check("Previous v7 snapshot without observed event time refused",
          ngc_status_record_decode(&cfg, previous_voltage, sizeof previous_voltage, r.captured_ms, &out) == NGC_STATUS_RECORD_INVALID);
    unsigned char previous_raw[4224u];
    memcpy(previous_raw, b, sizeof previous_raw - 4u);
    ngc_record_put(previous_raw + 8, 5, 4);
    ngc_record_put(previous_raw + 12, sizeof previous_raw, 4);
    ngc_record_put(previous_raw + sizeof previous_raw - 4, ngc_record_crc32(previous_raw, sizeof previous_raw - 4), 4);
    check("Previous v5 snapshot without independent voltage refused",
          ngc_status_record_decode(&cfg, previous_raw, sizeof previous_raw, r.captured_ms, &out) == NGC_STATUS_RECORD_INVALID);
    unsigned char previous[3968u];
    memcpy(previous, b, sizeof previous - 4u);
    ngc_record_put(previous + 8, 3, 4);
    ngc_record_put(previous + 12, sizeof previous, 4);
    ngc_record_put(previous + sizeof previous - 4, ngc_record_crc32(previous, sizeof previous - 4), 4);
    check("Previous authenticated-transport snapshot without raw status refused",
          ngc_status_record_decode(&cfg, previous, sizeof previous, r.captured_ms, &out) == NGC_STATUS_RECORD_INVALID);
    unsigned char legacy[3960];
    memcpy(legacy, b, sizeof legacy - 4);
    ngc_record_put(legacy + 8, 1, 4);
    ngc_record_put(legacy + 12, sizeof legacy, 4);
    ngc_record_put(legacy + sizeof legacy - 4, ngc_record_crc32(legacy, sizeof legacy - 4), 4);
    check("Legacy snapshot without transport evidence is refused",
          ngc_status_record_decode(&cfg, legacy, sizeof legacy, r.captured_ms, &out) == NGC_STATUS_RECORD_INVALID);
    struct ngc_group restored;
    check("Status record cannot be restored as durable event state",
          ngc_state_restore(&cfg, b, sizeof b, &restored) == NGC_STATE_INVALID);
    unsigned char identity[NGC_STATE_SIZE];
    check("Policy identity alone is not a valid event record",
          ngc_state_config_identity(&cfg, identity, sizeof identity) &&
          ngc_state_restore(&cfg, identity, sizeof identity, &restored) == NGC_STATE_INVALID);
    s->phase = NGC_CTRL_READBACK;
    s->confirmed_group = 1;
    s->last_sample.published_group = 1;
    s->evaluator.battery_advancing = false;
    check("Pending publication retains distinct file and readback values",
          ngc_status_record_encode(&cfg, &r, b, sizeof b) &&
          ngc_status_record_decode(&cfg, b, sizeof b, r.captured_ms, &out) == NGC_STATUS_RECORD_OK &&
          out.status.file_group == 2 && out.status.confirmed_group == 1 &&
          out.status.last_sample.published_group == 1 && !out.status.evaluator.battery_advancing);
    s->phase = NGC_CTRL_BLOCKED;
    s->fault = NGC_CTRL_RECONCILE;
    s->running = false; s->sample_fresh = false;
    s->confirmed_group_known = false; s->file_group_known = false;
    check("Blocked record retains mismatch without implying live state",
          ngc_status_record_encode(&cfg, &r, b, sizeof b) &&
          ngc_status_record_decode(&cfg, b, sizeof b, r.captured_ms, &out) == NGC_STATUS_RECORD_OK &&
          out.status.fault == NGC_CTRL_RECONCILE && !out.status.running && !out.status.sample_fresh);
    memcpy(b, original, sizeof b);
    r.pid = 0;
    check("Invalid PID rejected and buffer unchanged",
          !ngc_status_record_encode(&cfg, &r, b, sizeof b) && !memcmp(b, original, sizeof b));
    r.pid = 1234;
    s->evaluator.next_charge_centi = 6900;
    check("Inconsistent derived threshold refused",
          !ngc_status_record_encode(&cfg, &r, b, sizeof b) && !memcmp(b, original, sizeof b));
    check("Null and wrong capacity refused",
          !ngc_status_record_encode(&cfg, NULL, b, sizeof b) &&
          !ngc_status_record_encode(&cfg, &r, b, sizeof b - 1) &&
          ngc_status_record_decode(&cfg, NULL, sizeof b, r.captured_ms, &out) == NGC_STATUS_RECORD_INVALID);
    printf("Status record summary: %u passed, %u failed\n", passed, failed);
    return failed != 0;
}
