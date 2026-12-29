/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "status_format.h"
#include "log.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

struct writer {
    char text[NGC_STATUS_TEXT_MAX];
    size_t used;
    bool ok;
};

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 2, 3)))
#endif
static void append(struct writer *w, const char *fmt, ...)
{
    if (!w->ok) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(w->text + w->used, sizeof w->text - w->used, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= sizeof w->text - w->used)
        w->ok = false;
    else
        w->used += (size_t)n;
}

static const char *phase(enum ngc_controller_phase p)
{
    switch (p) {
    case NGC_CTRL_CLOSED: return "closed";
    case NGC_CTRL_STARTUP: return "startup reconciliation";
    case NGC_CTRL_READY: return "ready";
    case NGC_CTRL_READBACK: return "awaiting read-back";
    case NGC_CTRL_BLOCKED: return "blocked";
    }
    return NULL;
}

static const char *power(enum ngc_power p)
{
    switch (p) {
    case NGC_POWER_UNKNOWN: return "unknown";
    case NGC_POWER_ONLINE: return "mains";
    case NGC_POWER_BATTERY: return "battery";
    }
    return NULL;
}

static const char *observation(enum ngc_status_observation o)
{
    switch (o) {
    case NGC_STATUS_UNOBSERVED: return "unobserved";
    case NGC_STATUS_FRESH: return "fresh";
    case NGC_STATUS_UNKNOWN: return "unknown";
    case NGC_STATUS_STALE: return "stale";
    case NGC_STATUS_BLOCKED: return "blocked";
    }
    return NULL;
}

static void duration_value(struct writer *w, uint64_t ms)
{
    uint64_t secs = ms / 1000u;
    append(w, "%" PRIu64 ":%02" PRIu64 ":%02" PRIu64 ".%03" PRIu64,
           secs / 3600u, (secs / 60u) % 60u, secs % 60u, ms % 1000u);
}

static void duration(struct writer *w, const char *label, uint64_t ms,
                     const char *suffix)
{
    append(w, "%s: ", label);
    duration_value(w, ms);
    append(w, "%s\n", suffix);
}

static bool utc_text(uint64_t utc_s, char date[32])
{
    if (!utc_s || utc_s > NGC_EVENT_UTC_MAX) return false;
    time_t t = (time_t)utc_s;
    struct tm tm;
    return t > 0 && (uint64_t)t == utc_s && gmtime_r(&t, &tm) &&
           strftime(date, 32, "%Y-%m-%d %H:%M:%S UTC", &tm) != 0;
}

static void event_time(struct writer *w, const struct ngc_runtime_status *s)
{
    char date[32];
    if (s->event_age_known && utc_text(s->event_start_utc_s, date))
        append(w, "Event first observed: %s\n", date);
    else append(w, "Event first observed: unavailable\n");
    if (s->event_age_known)
        duration(w, "Event age (elapsed; not battery time)", s->event_age_ms,
                 s->running ? "" : " (at snapshot)");
    else append(w, "Event age (elapsed; not battery time): unavailable\n");
}

static void estimate(struct writer *w, const struct ngc_runtime_status *s,
                     bool ready, uint64_t utc_now_s)
{
    const struct ngc_status_view *v = &s->evaluator;
    char date[32];
    /* Use the last observed remaining battery duration, without crediting
     * the sample age. Round the duration up to a whole second. */
    uint64_t seconds = v->time_remaining_ms / 1000u +
                       (v->time_remaining_ms % 1000u != 0 ? 1u : 0u);
    if (ready && v->event_active && v->battery_advancing &&
        v->power == NGC_POWER_BATTERY && s->last_sample.sample.power == NGC_POWER_BATTERY &&
        seconds != 0 && utc_now_s != 0 && utc_now_s <= NGC_EVENT_UTC_MAX &&
        seconds <= NGC_EVENT_UTC_MAX - utc_now_s && utc_text(utc_now_s + seconds, date))
        append(w, "  Estimated time criterion: %s (conditional; continuous battery, charge may trigger earlier)\n", date);
    else append(w, "  Estimated time criterion: unavailable\n");
}

static void remaining_rules(struct writer *w, const struct ngc_policy *policy, unsigned group_no)
{
    append(w, "\nConfigured thresholds above desired group:\n");
    for (size_t i = 0; i < policy->count; ++i) {
        const struct ngc_rule *r = &policy->rules[i];
        if (r->group <= group_no) continue;
        append(w, "  Group %u: ", r->group);
        if (r->use_time) {
            append(w, "battery time >= ");
            duration_value(w, r->time_ms);
        }
        if (r->use_charge) {
            if (r->use_time) append(w, " OR ");
            append(w, "charge <= %u.%02u%%", r->charge_centi / 100u, r->charge_centi % 100u);
        }
        append(w, "\n");
    }
}

static void group(struct writer *w, const char *label, bool known, unsigned value)
{
    if (known)
        append(w, "%s: %u\n", label, value);
    else
        append(w, "%s: unavailable\n", label);
}

static bool valid(const struct ngc_runtime_status *s)
{
    const struct ngc_status_view *v = &s->evaluator;
    if (!phase(s->phase) || s->fault < NGC_CTRL_NO_FAULT ||
        s->fault > NGC_CTRL_CLOCK || !observation(v->observation) ||
        !power(v->power) || v->current_group > NGC_MAX_GROUP ||
        v->next_group > NGC_MAX_GROUP || v->next_time_group > NGC_MAX_GROUP ||
        v->next_charge_group > NGC_MAX_GROUP ||
        v->next_charge_centi > NGC_CHARGE_FULL ||
        s->file_group > NGC_MAX_GROUP || s->confirmed_group > NGC_MAX_GROUP)
        return false;
    if (s->attempt_known &&
        s->nut != NGC_NUT_OK && s->nut != NGC_NUT_ERROR && s->nut != NGC_NUT_TIMEOUT)
        return false;
    if (s->attempt_known && s->nut == NGC_NUT_OK &&
        (!power(s->last_sample.sample.power) ||
         s->last_sample.published_group > NGC_MAX_GROUP ||
         (s->last_sample.sample.charge_valid &&
          s->last_sample.sample.charge_centi > NGC_CHARGE_FULL)))
        return false;
    if (s->sample_fresh && (!s->running || !s->attempt_known || s->nut != NGC_NUT_OK))
        return false;
    if (s->event_age_known ?
        (!v->state_known || !v->event_active || s->event_age_ms < v->battery_ms ||
         v->online_ms > s->event_age_ms - v->battery_ms || s->event_start_utc_s > NGC_EVENT_UTC_MAX) :
        (s->event_age_ms != 0 || s->event_start_utc_s != 0))
        return false;
    return true;
}

bool ngc_status_format(const struct ngc_runtime_status *s,
                       enum ngc_mode mode, enum ngc_transport transport,
                       const struct ngc_policy *policy, uint64_t utc_now_s,
                       char *out, size_t capacity)
{
    if (!s || !out || capacity == 0 ||
        (mode != NGC_MODE_TEST && mode != NGC_MODE_LIVE) ||
        (transport != NGC_TRANSPORT_PLAIN && transport != NGC_TRANSPORT_TLS_REQUIRED) ||
        !valid(s) || !ngc_status_policy_matches(&s->evaluator, policy) ||
        !ngc_nut_raw_status_valid(s->last_sample.raw_status, s->nut == NGC_NUT_OK) ||
        !ngc_nut_voltage_consistent(&s->voltage, transport) ||
        (s->voltage.security == NGC_NUT_SECURITY_UNKNOWN
         ? s->voltage_age_ms != 0 : !s->sample_fresh) ||
        (s->attempt_known && s->nut == NGC_NUT_OK
         ? !ngc_nut_security_matches(transport, s->last_sample.security)
         : s->last_sample.security != NGC_NUT_SECURITY_UNKNOWN))
        return false;
    const struct ngc_status_view *v = &s->evaluator;
    struct writer w = { .ok = true };
    const bool fresh = s->sample_fresh && s->running;
    const bool ready = fresh && s->phase == NGC_CTRL_READY &&
                       v->observation == NGC_STATUS_FRESH;
    append(&w, "NUT Group Controller [%s]\n", mode == NGC_MODE_TEST ? "TEST" : "LIVE");
    append(&w, "Controller: %s (%s)\nFault: %s\n",
           phase(s->phase), s->running ? "running" : "not running",
           s->fault == NGC_CTRL_NO_FAULT ? "none" : ngc_log_fault(s->fault));
    append(&w, "Transport configured: %s\nTransport observed: %s\n",
           transport == NGC_TRANSPORT_TLS_REQUIRED ? "TLS_REQUIRED" : "PLAIN",
           !fresh ? "unavailable" :
           s->last_sample.security == NGC_NUT_SECURITY_TLS_VERIFIED ?
           "TLS (peer verified; last fresh query)" : "PLAIN (unencrypted; last fresh query)");
    if (!s->attempt_known)
        append(&w, "NUT observation: unavailable\n");
    else {
        const char *result = s->nut == NGC_NUT_TIMEOUT ? "timeout" :
                             s->nut == NGC_NUT_ERROR ? "failed" :
                             fresh ? "fresh" : "not current";
        append(&w, "NUT observation: %s\n", result);
        duration(&w, "Last NUT attempt age", s->attempt_age_ms, "");
    }
    const char *power_text = fresh ? power(s->last_sample.sample.power) : "unavailable";
    if (!power_text) return false;
    append(&w, "UPS power: %s\n", power_text);
    append(&w, "NUT raw status: %s\n", fresh ? s->last_sample.raw_status : "unavailable");
    if (fresh && s->last_sample.sample.charge_valid)
        append(&w, "Battery charge: %u.%02u%%\n", s->last_sample.sample.charge_centi / 100u,
               s->last_sample.sample.charge_centi % 100u);
    else
        append(&w, "Battery charge: unavailable\n");
    if (fresh && s->voltage.security != NGC_NUT_SECURITY_UNKNOWN) {
        append(&w, "Battery voltage: %s V\n", s->voltage.value);
        duration(&w, "Battery voltage age", s->voltage_age_ms, "");
    } else append(&w, "Battery voltage: unavailable\n");
    append(&w, "\n");
    group(&w, "Desired group (evaluator)", v->state_known, v->current_group);
    group(&w, "Last known file group", s->file_group_known, s->file_group);
    group(&w, "Observed NUT group", fresh, s->last_sample.published_group);
    group(&w, "Last confirmed group", s->confirmed_group_known, s->confirmed_group);
    append(&w, "\nEvaluator observation: %s\n",
           ready ? observation(v->observation) :
           v->observation == NGC_STATUS_FRESH ? "not current for decisions" :
           observation(v->observation));
    if (!v->state_known)
        append(&w, "Event: unavailable\n");
    else {
        append(&w, "Event: %s\n", v->event_active ? "active" : "idle");
        if (v->event_active) event_time(&w, s);
        duration(&w, "Accumulated battery time", v->battery_ms,
                 ready && v->battery_advancing ? " (observed; advancing conditionally)" : " (frozen)");
        duration(&w, "Stable mains time", v->online_ms,
                 ready && v->recovery_advancing ? " (observed; advancing conditionally)" : " (frozen)");
        duration(&w, "Reset delay", v->reset_ms, "");
        if (v->event_active)
            duration(&w, "Reset remaining", v->reset_remaining_ms,
                     ready && v->recovery_advancing ? " (conditional)" : " (not counting down)");
        append(&w, "\n");
        if (v->next_group == 0)
            append(&w, "Next group: none\n");
        else
            append(&w, "Next configured group: %u (groups may be skipped)\n", v->next_group);
        if (v->next_time_group != 0) {
            append(&w, "Next time criterion (group %u)\n", v->next_time_group);
            duration(&w, "  Threshold", v->next_time_ms, "");
            duration(&w, "  Remaining battery time", v->time_remaining_ms,
                     ready && v->battery_advancing ? " (conditional)" : " (not counting down)");
            estimate(&w, s, ready, utc_now_s);
        }
        if (v->next_charge_group != 0)
            append(&w, "Next charge criterion (group %u): <= %u.%02u%%\n",
                   v->next_charge_group, v->next_charge_centi / 100u,
                   v->next_charge_centi % 100u);
        if (v->next_group != 0) remaining_rules(&w, policy, v->current_group);
    }
    if (!w.ok || w.used >= capacity) return false;
    memcpy(out, w.text, w.used + 1u);
    return true;
}
