/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "runtime.h"

#include "monotonic.h"

bool ngc_runtime_open(struct ngc_runtime *r, const struct ngc_config *cfg,
                      int state_dir, int publish_dir, gid_t reader_gid,
                      bool allow_initialise)
{
    if (r == NULL || r->opened || r->controller.phase != NGC_CTRL_CLOSED ||
        cfg == NULL || cfg->interval_s == 0 || cfg->interval_s > 86400 ||
        cfg->connect_timeout_s == 0 || cfg->connect_timeout_s > 86400 ||
        cfg->query_timeout_s == 0 || cfg->query_timeout_s > 86400)
        return false;
    uint64_t interval = (uint64_t)cfg->interval_s * 1000u;
    /* One scheduled poll interval plus one grace interval and the full
     * independent query deadline. No extension on stale responses. */
    uint64_t readback = 2u * interval + (uint64_t)cfg->query_timeout_s * 1000u;
    if (!ngc_controller_open(&r->controller, cfg, state_dir, publish_dir,
                             reader_gid, allow_initialise, readback))
        return false;
    r->interval_ms = interval;
    r->opened = true;
    return true;
}

void ngc_runtime_enable_voltage(struct ngc_runtime *r)
{
    if (r != NULL && r->opened && !r->stopping && !r->failed)
        r->voltage_enabled = true;
}

static void clear_voltage(struct ngc_runtime *r)
{
    r->voltage = (struct ngc_nut_voltage){0};
    r->voltage_ms = 0;
}

/* Optional work is never waited on by the mandatory path. If it is
 * still running when mandatory work is due, cancel without reaping
 * synchronously. An unexpected reap failure only disables diagnostics. */
static void cancel_voltage(struct ngc_runtime *r)
{
    if (r->voltage_reader.fd >= 0) {
        ngc_nut_cancel(&r->voltage_reader);
        clear_voltage(r);
    }
}

static void reap_voltage(struct ngc_runtime *r)
{
    if (r->voltage_reader.pid > 0 && r->voltage_reader.fd < 0 &&
        ngc_nut_reap(&r->voltage_reader) < 0) {
        r->voltage_disabled = true;
        clear_voltage(r);
    }
}

static void voltage_idle(struct ngc_runtime *r, uint64_t now)
{
    if (!r->voltage_enabled || r->voltage_disabled) return;
    const struct ngc_config *cfg = &r->controller.store.config;
    /* Require an already reconciled, current mandatory observation. */
    if (!r->status_attempt_known || r->status_nut != NGC_NUT_OK ||
        now < r->status_attempt_ms ||
        now - r->status_attempt_ms > cfg->policy.max_gap_ms) {
        cancel_voltage(r);
        clear_voltage(r);
        return;
    }
    if (r->voltage_reader.fd >= 0) {
        struct ngc_nut_voltage v;
        enum ngc_nut_result result = ngc_nut_voltage_poll(&r->voltage_reader, &v);
        if (result == NGC_NUT_PENDING) return;
        uint64_t completed;
        if (result == NGC_NUT_OK && ngc_monotonic_ms(&completed) && completed >= now) {
            r->voltage = v;
            r->voltage_ms = completed;
        } else clear_voltage(r);
        return;
    }
    if (r->voltage_reader.pid > 0) return;
    /* Keep an already fresh measurement during read-back but do not
     * start new diagnostic work while a publication awaits confirmation. */
    if (r->controller.phase != NGC_CTRL_READY) return;
    /* Leave 100 ms before the next mandatory poll and give diagnostic
     * work at most one second. Skip a short idle window altogether.
     * Neither a missed window nor a failed GET changes next_query_ms. */
    if (now < r->next_voltage_ms || r->next_query_ms - now < 250u) return;
    const uint64_t period = ngc_voltage_period_ms(cfg);
    if (now > UINT64_MAX - period) return;
    r->next_voltage_ms = now + period;
    if (!ngc_nut_voltage_start(&r->voltage_reader, cfg)) {
        clear_voltage(r);
        return;
    }
    uint64_t deadline = r->next_query_ms - 100u;
    if (deadline > now + 1000u) deadline = now + 1000u;
    if (r->voltage_reader.deadline_ms > deadline)
        r->voltage_reader.deadline_ms = deadline;
}

static enum ngc_runtime_result fail(struct ngc_runtime *r)
{
    r->failed = true;
    ngc_nut_cancel(&r->reader);
    ngc_nut_cancel(&r->voltage_reader);
    clear_voltage(r);
    return NGC_RUNTIME_FAILED;
}

void ngc_runtime_stop(struct ngc_runtime *r)
{
    if (r != NULL && r->opened) {
        r->stopping = true;
        ngc_nut_cancel(&r->reader);
        ngc_nut_cancel(&r->voltage_reader);
        clear_voltage(r);
    }
}

bool ngc_runtime_close(struct ngc_runtime *r)
{
    if (r == NULL || r->reader.pid != 0 || r->reader.fd != -1 ||
        r->voltage_reader.pid != 0 || r->voltage_reader.fd != -1)
        return false;
    ngc_controller_close(&r->controller);
    *r = (struct ngc_runtime)NGC_RUNTIME_INITIALIZER;
    return true;
}

/* A civil timestamp is useful only at the actual first accepted battery
 * observation. Never derive it from a later wall clock or accumulated
 * time, and never make failure of this clock affect the controller. */
static uint64_t wall_seconds(void)
{
    struct timespec time;
    if (clock_gettime(CLOCK_REALTIME, &time) != 0 || time.tv_sec <= 0 ||
        (uint64_t)time.tv_sec > NGC_EVENT_UTC_MAX)
        return 0;
    return (uint64_t)time.tv_sec;
}

static enum ngc_runtime_result observed(struct ngc_runtime *r,
                                         struct ngc_runtime_report *report,
                                         enum ngc_nut_result result,
                                         struct ngc_nut_snapshot snapshot)
{
    uint64_t now;
    if (!ngc_monotonic_ms(&now)) return fail(r);
    /* Do not resurrect pre-gap voltage after a new successful mandatory
     * observation, even if its independent age has not expired yet. */
    if (result != NGC_NUT_OK || !r->status_attempt_known ||
        r->status_nut != NGC_NUT_OK || now < r->status_attempt_ms ||
        now - r->status_attempt_ms > r->controller.store.config.policy.max_gap_ms)
        clear_voltage(r);
    r->status_attempt_known = true;
    r->status_attempt_ms = now;
    r->status_nut = result;
    r->status_sample = result == NGC_NUT_OK ? snapshot : (struct ngc_nut_snapshot){0};
    const bool was_active = r->controller.state.active;
    const uint64_t event_wall = !was_active && result == NGC_NUT_OK &&
        snapshot.sample.power == NGC_POWER_BATTERY ? wall_seconds() : 0;
    report->nut = result;
    report->snapshot = snapshot;
    report->controller = ngc_controller_observe(&r->controller, now,
                                                result == NGC_NUT_OK ? &snapshot : NULL);
    if (report->controller == NGC_CTRL_ERROR)
        return fail(r);
    if (!r->controller.state.active) {
        r->event_start_known = false;
        r->event_start_ms = 0;
        r->event_start_utc_s = 0;
    } else if (!was_active) {
        /* Only a successfully accepted transition establishes a start.
         * Restored active state intentionally has no start timestamp. */
        r->event_start_known = true;
        r->event_start_ms = now;
        r->event_start_utc_s = event_wall;
    }
    if (report->controller == NGC_CTRL_PUBLISHED)
        r->next_query_ms = now; /* request read-back as soon as the child reaps */
    return NGC_RUNTIME_OBSERVED;
}

enum ngc_runtime_result ngc_runtime_step(struct ngc_runtime *r,
                                         struct ngc_runtime_report *report)
{
    if (report != NULL) *report = (struct ngc_runtime_report){0};
    if (r == NULL || !r->opened || report == NULL)
        return NGC_RUNTIME_FAILED;
    if (r->stopping) {
        int reaped = ngc_nut_reap(&r->reader);
        int diagnostic = ngc_nut_reap(&r->voltage_reader);
        if (reaped < 0 || diagnostic < 0) return NGC_RUNTIME_FAILED;
        return reaped == 1 && diagnostic == 1 ? NGC_RUNTIME_STOPPED : NGC_RUNTIME_STOPPING;
    }
    if (r->failed)
        return NGC_RUNTIME_FAILED;

    uint64_t now;
    if (!ngc_monotonic_ms(&now) || !ngc_controller_tick(&r->controller, now))
        return fail(r);

    /* WNOHANG only: never gate mandatory work on an optional child's
     * exit, even if all subsequent mandatory polls run back-to-back. */
    reap_voltage(r);
    if (r->reader.fd >= 0) {
        struct ngc_nut_snapshot snapshot = {0};
        enum ngc_nut_result result = ngc_nut_poll(&r->reader, &snapshot);
        if (result == NGC_NUT_PENDING)
            return NGC_RUNTIME_IDLE; /* not a failed observation */
        return observed(r, report, result, snapshot);
    }

    if (r->reader.pid > 0) {
        int reaped = ngc_nut_reap(&r->reader);
        if (reaped < 0) return fail(r);
        if (reaped == 0) return NGC_RUNTIME_IDLE;
    }
    if (now < r->next_query_ms) {
        voltage_idle(r, now);
        return NGC_RUNTIME_IDLE;
    }
    cancel_voltage(r);
    if (now > UINT64_MAX - r->interval_ms) return fail(r);
    r->next_query_ms = now + r->interval_ms;
    if (!ngc_nut_start(&r->reader, &r->controller.store.config))
        return observed(r, report, NGC_NUT_ERROR, (struct ngc_nut_snapshot){0});
    return NGC_RUNTIME_IDLE;
}

bool ngc_runtime_inspect(const struct ngc_runtime *r, uint64_t now_ms,
                         struct ngc_runtime_status *out)
{
    if (r == NULL || out == NULL || !r->opened ||
        (r->controller.seen_clock && now_ms < r->controller.last_ms) ||
        (r->status_attempt_known && now_ms < r->status_attempt_ms) ||
        (r->voltage.security != NGC_NUT_SECURITY_UNKNOWN && now_ms < r->voltage_ms) ||
        (r->event_start_known && now_ms < r->event_start_ms))
        return false;
    const struct ngc_controller *c = &r->controller;
    struct ngc_runtime_status v = {0};
    if (!ngc_status_project(&c->state, now_ms, &v.evaluator))
        return false;
    v.phase = c->phase;
    v.fault = c->fault;
    v.running = !r->stopping && !r->failed &&
                c->phase != NGC_CTRL_CLOSED && c->phase != NGC_CTRL_BLOCKED;
    v.attempt_known = r->status_attempt_known;
    if (v.attempt_known) {
        v.nut = r->status_nut;
        v.attempt_age_ms = now_ms - r->status_attempt_ms;
        v.last_sample = r->status_sample;
        v.sample_fresh = v.running && v.nut == NGC_NUT_OK &&
                         v.attempt_age_ms <= c->state.policy.max_gap_ms;
    }
    if (v.sample_fresh && r->voltage.security != NGC_NUT_SECURITY_UNKNOWN &&
        now_ms >= r->voltage_ms &&
        now_ms - r->voltage_ms <= 2u * ngc_voltage_period_ms(&c->store.config)) {
        v.voltage = r->voltage;
        v.voltage_age_ms = now_ms - r->voltage_ms;
    }
    if (v.evaluator.state_known && v.evaluator.event_active && r->event_start_known) {
        v.event_age_known = true;
        v.event_start_utc_s = r->event_start_utc_s;
        v.event_age_ms = now_ms - r->event_start_ms;
    }
    v.file_group_known = c->phase != NGC_CTRL_CLOSED &&
                         c->phase != NGC_CTRL_BLOCKED && !c->publisher.failed;
    if (v.file_group_known)
        v.file_group = c->publisher.current;
    v.confirmed_group_known = c->phase == NGC_CTRL_READY ||
                              c->phase == NGC_CTRL_READBACK;
    if (v.confirmed_group_known)
        v.confirmed_group = c->confirmed_group;
    /* Never imply that time is progressing while awaiting confirmation,
     * after stop/failure or with an unavailable NUT observation. */
    if (!v.sample_fresh || c->phase != NGC_CTRL_READY) {
        v.evaluator.battery_advancing = false;
        v.evaluator.recovery_advancing = false;
    }
    *out = v;
    return true;
}
