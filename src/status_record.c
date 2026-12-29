/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "status_record.h"
#include "record_bytes.h"

#include <limits.h>
#include <string.h>

/* All diagnostic fields are uint64_t on the wire, including booleans and
 * small enums. No structure padding, pointers or native ABI are copied. */
#define FIELDS(X) \
    X(captured_ms, uint64_t, UINT64_MAX) \
    X(pid, uint64_t, INT_MAX) \
    X(start_ticks, uint64_t, UINT64_MAX) \
    X(status.phase, enum ngc_controller_phase, NGC_CTRL_BLOCKED) \
    X(status.fault, enum ngc_controller_fault, NGC_CTRL_CLOCK) \
    X(status.running, bool, 1) \
    X(status.attempt_known, bool, 1) \
    X(status.nut, enum ngc_nut_result, NGC_NUT_TIMEOUT) \
    X(status.attempt_age_ms, uint64_t, UINT64_MAX) \
    X(status.sample_fresh, bool, 1) \
    X(status.last_sample.sample.power, enum ngc_power, NGC_POWER_BATTERY) \
    X(status.last_sample.sample.charge_valid, bool, 1) \
    X(status.last_sample.sample.charge_centi, unsigned, NGC_CHARGE_FULL) \
    X(status.last_sample.published_group, unsigned, NGC_MAX_GROUP) \
    X(status.file_group_known, bool, 1) \
    X(status.file_group, unsigned, NGC_MAX_GROUP) \
    X(status.confirmed_group_known, bool, 1) \
    X(status.confirmed_group, unsigned, NGC_MAX_GROUP) \
    X(status.evaluator.observation, enum ngc_status_observation, NGC_STATUS_BLOCKED) \
    X(status.evaluator.age_known, bool, 1) \
    X(status.evaluator.age_ms, uint64_t, UINT64_MAX) \
    X(status.evaluator.power, enum ngc_power, NGC_POWER_BATTERY) \
    X(status.evaluator.state_known, bool, 1) \
    X(status.evaluator.event_active, bool, 1) \
    X(status.evaluator.current_group, unsigned, NGC_MAX_GROUP) \
    X(status.evaluator.battery_ms, uint64_t, UINT64_MAX) \
    X(status.evaluator.online_ms, uint64_t, UINT64_MAX) \
    X(status.evaluator.reset_ms, uint64_t, UINT64_MAX) \
    X(status.evaluator.reset_remaining_ms, uint64_t, UINT64_MAX) \
    X(status.evaluator.battery_advancing, bool, 1) \
    X(status.evaluator.recovery_advancing, bool, 1) \
    X(status.evaluator.next_group, unsigned, NGC_MAX_GROUP) \
    X(status.evaluator.next_time_group, unsigned, NGC_MAX_GROUP) \
    X(status.evaluator.next_time_ms, uint64_t, UINT64_MAX) \
    X(status.evaluator.time_remaining_ms, uint64_t, UINT64_MAX) \
    X(status.evaluator.next_charge_group, unsigned, NGC_MAX_GROUP) \
    X(status.evaluator.next_charge_centi, unsigned, NGC_CHARGE_FULL) \
    X(status.last_sample.security, enum ngc_nut_security, NGC_NUT_SECURITY_TLS_VERIFIED)

#define COUNT_FIELD(field, type, maximum) + 1
enum {
    FIELD_COUNT = 0 FIELDS(COUNT_FIELD),
    O_VERSION = 8, O_SIZE = 12, O_INTERVAL = 16, O_CONNECT = 24,
    O_QUERY = 32, O_IDENTITY = 40,
    FIXED_SIZE = O_IDENTITY + FIELD_COUNT * 8 + NGC_NUT_STATUS_CAPACITY + NGC_STATUS_VOLTAGE_BYTES + NGC_STATUS_EVENT_BYTES + 4
};
#undef COUNT_FIELD
_Static_assert(FIXED_SIZE + NGC_STATE_SIZE == NGC_STATUS_RECORD_SIZE, "status v9 size");
_Static_assert(FIXED_SIZE + NGC_STATE_TLS_SIZE == NGC_STATUS_RECORD_TLS_SIZE, "status v10 size");

size_t ngc_status_record_size(const struct ngc_config *cfg)
{
    size_t identity_size = ngc_state_record_size(cfg);
    return identity_size ? FIXED_SIZE + identity_size : 0;
}

static const unsigned char magic[8] = {'N','G','C','S','T','A','T','U'};

static bool valid_group(const struct ngc_policy *p, unsigned g)
{
    if (g == 0) return true;
    for (size_t i = 0; i < p->count; ++i)
        if (p->rules[i].group == g) return true;
    return false;
}

/* Validate captured state and independently derive policy thresholds
 * using the existing pure status projection. No evaluator is restored
 * for operational use. */
static bool consistent(const struct ngc_config *cfg, const struct ngc_status_record *r)
{
    const struct ngc_runtime_status *s = &r->status;
    const struct ngc_status_view *v = &s->evaluator;
    if (r->pid == 0 || !ngc_state_config_valid(cfg) ||
        cfg->interval_s == 0 || cfg->connect_timeout_s == 0 || cfg->query_timeout_s == 0 ||
        s->phase == NGC_CTRL_CLOSED ||
        (s->running && s->phase == NGC_CTRL_BLOCKED) ||
        (s->phase != NGC_CTRL_BLOCKED && s->fault != NGC_CTRL_NO_FAULT) ||
        (!s->attempt_known && (s->nut != NGC_NUT_PENDING || s->attempt_age_ms != 0)) ||
        (s->attempt_known && (s->nut == NGC_NUT_PENDING || s->attempt_age_ms > r->captured_ms)) ||
        (s->sample_fresh != (s->running && s->attempt_known && s->nut == NGC_NUT_OK &&
                             s->attempt_age_ms <= cfg->policy.max_gap_ms)) ||
        (s->nut == NGC_NUT_OK
         ? !ngc_nut_security_matches(cfg->transport, s->last_sample.security)
         : s->last_sample.security != NGC_NUT_SECURITY_UNKNOWN) ||
        (s->nut == NGC_NUT_OK
         ? !ngc_nut_raw_status_matches(s->last_sample.raw_status, cfg->ignore_off_status,
                                       s->last_sample.sample.power)
         : !ngc_nut_raw_status_valid(s->last_sample.raw_status, false)) ||
        (s->nut != NGC_NUT_OK &&
         (s->last_sample.sample.power != NGC_POWER_UNKNOWN ||
          s->last_sample.sample.charge_valid || s->last_sample.sample.charge_centi != 0 ||
          s->last_sample.published_group != 0)) ||
        !ngc_nut_voltage_consistent(&s->voltage, cfg->transport) ||
        (s->voltage.security == NGC_NUT_SECURITY_UNKNOWN
         ? s->voltage_age_ms != 0
         : (!s->sample_fresh || s->voltage_age_ms > r->captured_ms ||
            s->voltage_age_ms > 2u * ngc_voltage_period_ms(cfg))) ||
        (s->event_age_known
         ? (!v->state_known || !v->event_active || s->event_age_ms > r->captured_ms ||
            s->event_age_ms < v->battery_ms || v->online_ms > s->event_age_ms - v->battery_ms ||
            s->event_start_utc_s > NGC_EVENT_UTC_MAX)
         : (s->event_age_ms != 0 || s->event_start_utc_s != 0)) ||
        (s->file_group_known && !valid_group(&cfg->policy, s->file_group)) ||
        (s->confirmed_group_known && !valid_group(&cfg->policy, s->confirmed_group)) ||
        (s->confirmed_group_known != (s->phase == NGC_CTRL_READY || s->phase == NGC_CTRL_READBACK)) ||
        (s->phase == NGC_CTRL_BLOCKED && s->file_group_known) ||
        (!v->age_known && v->age_ms != 0) || v->age_ms > r->captured_ms ||
        (v->observation == NGC_STATUS_FRESH &&
         (!v->age_known || v->age_ms > cfg->policy.max_gap_ms || v->power == NGC_POWER_UNKNOWN)) ||
        (v->observation != NGC_STATUS_FRESH && v->power != NGC_POWER_UNKNOWN) ||
        ((v->battery_advancing || v->recovery_advancing) &&
         (!s->sample_fresh || s->phase != NGC_CTRL_READY || !v->event_active ||
          v->observation != NGC_STATUS_FRESH)) ||
        (v->battery_advancing && v->power != NGC_POWER_BATTERY) ||
        (v->recovery_advancing && v->power != NGC_POWER_ONLINE))
        return false;

    return ngc_status_policy_matches(v, &cfg->policy);
}

bool ngc_status_record_encode(const struct ngc_config *cfg,
                              const struct ngc_status_record *r,
                              unsigned char *out, size_t size)
{
    if (!r || !out || size == 0 || size != ngc_status_record_size(cfg))
        return false;
    const size_t identity_size = ngc_state_record_size(cfg);
    const size_t crc = size - 4;
    unsigned char b[NGC_STATUS_RECORD_MAX_SIZE] = {0};
    memcpy(b, magic, sizeof magic);
    ngc_record_put(b + O_VERSION, cfg->transport == NGC_TRANSPORT_TLS_REQUIRED ? 10u : 9u, 4);
    ngc_record_put(b + O_SIZE, size, 4);
    ngc_record_put(b + O_INTERVAL, cfg->interval_s, 8);
    ngc_record_put(b + O_CONNECT, cfg->connect_timeout_s, 8);
    ngc_record_put(b + O_QUERY, cfg->query_timeout_s, 8);
    if (!ngc_state_config_identity(cfg, b + O_IDENTITY, identity_size))
        return false;
    size_t off = O_IDENTITY + identity_size;
#define ENCODE(field, type, maximum) \
    do { \
        uint64_t n = (uint64_t)r->field; \
        if (n > (uint64_t)(maximum)) return false; \
        ngc_record_put(b + off, n, 8); off += 8; \
    } while (0);
    FIELDS(ENCODE)
#undef ENCODE
    if (!consistent(cfg, r)) return false;
    memcpy(b + off, r->status.last_sample.raw_status, NGC_NUT_STATUS_CAPACITY);
    off += NGC_NUT_STATUS_CAPACITY;
    ngc_record_put(b + off, r->status.voltage_age_ms, 8);
    ngc_record_put(b + off + 8, (uint64_t)r->status.voltage.security, 8);
    memcpy(b + off + 16, r->status.voltage.value, NGC_NUT_VOLTAGE_CAPACITY);
    off += NGC_STATUS_VOLTAGE_BYTES;
    ngc_record_put(b + off, r->status.event_age_known ? 1u : 0u, 8);
    ngc_record_put(b + off + 8, r->status.event_start_utc_s, 8);
    ngc_record_put(b + off + 16, r->status.event_age_ms, 8);
    ngc_record_put(b + crc, ngc_record_crc32(b, crc), 4);
    memcpy(out, b, size);
    return true;
}

enum ngc_status_record_result ngc_status_record_decode(
    const struct ngc_config *cfg, const unsigned char *data, size_t size,
    uint64_t now_ms, struct ngc_status_record *out)
{
    if (!out || !data || !ngc_state_config_valid(cfg) ||
        (size != NGC_STATUS_RECORD_SIZE && size != NGC_STATUS_RECORD_TLS_SIZE))
        return NGC_STATUS_RECORD_INVALID;
    const size_t crc = size - 4;
    const size_t identity_size = size - FIXED_SIZE;
    if (memcmp(data, magic, sizeof magic) != 0 ||
        ngc_record_get(data + O_VERSION, 4) != (size == NGC_STATUS_RECORD_TLS_SIZE ? 10u : 9u) ||
        ngc_record_get(data + O_SIZE, 4) != size ||
        ngc_record_get(data + crc, 4) != ngc_record_crc32(data, crc))
        return NGC_STATUS_RECORD_INVALID;
    if (size != ngc_status_record_size(cfg))
        return NGC_STATUS_RECORD_MISMATCH;
    unsigned char identity[NGC_STATE_MAX_SIZE];
    if (!ngc_state_config_identity(cfg, identity, identity_size))
        return NGC_STATUS_RECORD_INVALID;
    if (memcmp(data + O_IDENTITY, identity, identity_size) != 0 ||
        ngc_record_get(data + O_INTERVAL, 8) != cfg->interval_s ||
        ngc_record_get(data + O_CONNECT, 8) != cfg->connect_timeout_s ||
        ngc_record_get(data + O_QUERY, 8) != cfg->query_timeout_s)
        return NGC_STATUS_RECORD_MISMATCH;
    struct ngc_status_record r = {0};
    size_t off = O_IDENTITY + identity_size;
#define DECODE(field, type, maximum) \
    do { \
        uint64_t n = ngc_record_get(data + off, 8); off += 8; \
        if (n > (uint64_t)(maximum)) return NGC_STATUS_RECORD_INVALID; \
        r.field = (type)n; \
    } while (0);
    FIELDS(DECODE)
#undef DECODE
    memcpy(r.status.last_sample.raw_status, data + off, NGC_NUT_STATUS_CAPACITY);
    off += NGC_NUT_STATUS_CAPACITY;
    r.status.voltage_age_ms = ngc_record_get(data + off, 8);
    uint64_t voltage_security = ngc_record_get(data + off + 8, 8);
    if (voltage_security > NGC_NUT_SECURITY_TLS_VERIFIED) return NGC_STATUS_RECORD_INVALID;
    r.status.voltage.security = (enum ngc_nut_security)voltage_security;
    memcpy(r.status.voltage.value, data + off + 16, NGC_NUT_VOLTAGE_CAPACITY);
    off += NGC_STATUS_VOLTAGE_BYTES;
    uint64_t age_known = ngc_record_get(data + off, 8);
    if (age_known > 1u) return NGC_STATUS_RECORD_INVALID;
    r.status.event_age_known = age_known != 0;
    r.status.event_start_utc_s = ngc_record_get(data + off + 8, 8);
    r.status.event_age_ms = ngc_record_get(data + off + 16, 8);
    if (!consistent(cfg, &r) || now_ms < r.captured_ms)
        return NGC_STATUS_RECORD_INVALID;
    const uint64_t delta = now_ms - r.captured_ms;
    if (delta > cfg->policy.max_gap_ms)
        return NGC_STATUS_RECORD_STALE;

    /* Ages are bounded by capture time, so addition cannot overflow.
     * A stale successful NUT sample becomes unavailable to rendering.
     * Never add elapsed time to observed battery or recovery counters. */
    struct ngc_runtime_status *s = &r.status;
    struct ngc_status_view *v = &s->evaluator;
    if (s->attempt_known) {
        s->attempt_age_ms += delta;
        if (s->attempt_age_ms > cfg->policy.max_gap_ms)
            s->sample_fresh = false;
    }
    /* Event age is elapsed controller time, not evidence of battery
     * operation. It grows even when observed counters are frozen. */
    if (s->event_age_known && s->running)
        s->event_age_ms += delta;
    if (s->voltage.security != NGC_NUT_SECURITY_UNKNOWN) {
        s->voltage_age_ms += delta;
        if (!s->sample_fresh || s->voltage_age_ms > 2u * ngc_voltage_period_ms(cfg)) {
            s->voltage = (struct ngc_nut_voltage){0};
            s->voltage_age_ms = 0;
        }
    }
    if (v->age_known) {
        v->age_ms += delta;
        if (v->observation != NGC_STATUS_BLOCKED && v->age_ms > cfg->policy.max_gap_ms) {
            v->observation = NGC_STATUS_STALE;
            v->power = NGC_POWER_UNKNOWN;
        }
    }
    if (!s->sample_fresh || v->observation != NGC_STATUS_FRESH) {
        v->battery_advancing = false;
        v->recovery_advancing = false;
    }
    /* captured_ms is preserved as the original snapshot identity;
     * decoded status ages are now relative to now_ms, not captured_ms. */
    *out = r;
    return NGC_STATUS_RECORD_OK;
}
