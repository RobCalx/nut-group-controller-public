/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "log.h"
#include <stdarg.h>
#include <stdio.h>

bool ngc_log_init(struct ngc_log *l, const struct ngc_config *cfg,
                  ngc_log_sink sink, void *context)
{
    if (!l || !cfg || !sink || cfg->log_level < NGC_LOG_ERROR ||
        cfg->log_level > NGC_LOG_DEBUG || cfg->log_repeat_s == 0 ||
        cfg->log_repeat_s > 86400) return false;
    *l = (struct ngc_log){
        .level = cfg->log_level,
        .repeat_ms = (uint64_t)cfg->log_repeat_s * 1000u,
        .sink = sink, .context = context
    };
    return true;
}

static bool enabled(const struct ngc_log *l, enum ngc_priority p)
{
    static const enum ngc_priority limits[] = {
        NGC_PRIO_ERROR, NGC_PRIO_WARNING, NGC_PRIO_INFO, NGC_PRIO_DEBUG
    };
    return l && l->sink && l->level >= NGC_LOG_ERROR && l->level <= NGC_LOG_DEBUG &&
           p >= NGC_PRIO_ERROR && p <= limits[l->level];
}

void ngc_log_message(struct ngc_log *l, enum ngc_priority p, const char *format, ...)
{
    if (!enabled(l, p) || !format) return;
    char message[256];
    va_list ap;
    va_start(ap, format);
    int n = vsnprintf(message, sizeof message, format, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= sizeof message) return;
    /* Even a mistaken future caller cannot inject another journal line. */
    for (int i = 0; i < n; ++i) {
        unsigned char c = (unsigned char)message[i];
        if (c < 32u || c == 127u) message[i] = '?';
    }
    l->sink(l->context, p, message);
}

void ngc_log_stderr(void *context, enum ngc_priority p, const char *message)
{
    const enum ngc_mode *mode = context;
    (void)fprintf(stderr, "<%d>%s: %s\n", (int)p,
                  mode && *mode == NGC_MODE_LIVE ? "LIVE" : "TEST", message);
}

static void warning(struct ngc_log *l, struct ngc_warning *w,
                    uint64_t now, bool active, const char *message, const char *clear)
{
    if (active) {
        if (!w->active || (now >= w->last_ms && now - w->last_ms >= l->repeat_ms)) {
            ngc_log_message(l, NGC_PRIO_WARNING, "%s", message);
            w->last_ms = now;
        }
    } else if (w->active) {
        ngc_log_message(l, NGC_PRIO_NOTICE, "%s", clear);
    }
    w->active = active;
}

const char *ngc_log_fault(enum ngc_controller_fault fault)
{
    switch (fault) {
    case NGC_CTRL_NO_FAULT: return "runtime";
    case NGC_CTRL_BAD_CONFIG: return "invalid configuration";
    case NGC_CTRL_STORAGE: return "persistent state";
    case NGC_CTRL_PUBLICATION: return "publication";
    case NGC_CTRL_RECONCILE: return "reconciliation mismatch";
    case NGC_CTRL_TIMEOUT: return "readback deadline";
    case NGC_CTRL_CLOCK: return "monotonic clock";
    }
    return "unknown controller fault";
}

void ngc_log_observe(struct ngc_log *l, uint64_t now,
                     const struct ngc_runtime_report *r, const struct ngc_controller *c)
{
    if (!l || !r || !c || r->nut == NGC_NUT_PENDING) return;
    bool lost = r->nut != NGC_NUT_OK;
    warning(l, &l->nut, now, lost,
            r->nut == NGC_NUT_TIMEOUT ? "NUT observation unavailable (query timeout)" :
                                       "NUT observation unavailable (read or validation failure)",
            "NUT observations recovered");
    if (!lost) {
        enum ngc_power power = r->snapshot.sample.power;
        bool unknown = power != NGC_POWER_ONLINE && power != NGC_POWER_BATTERY;
        warning(l, &l->power, now, unknown, "UPS power status uncertain",
                "UPS power status confirmed");
        if (!unknown && power != l->last_power) {
            ngc_log_message(l, NGC_PRIO_INFO, "%s",
                            power == NGC_POWER_ONLINE ? "UPS reports mains power" :
                                                       "UPS reports battery power");
            l->last_power = power;
        }
        /* Unknown power and communication failure cannot prove recovery.
         * Charge is needed for battery rules only. */
        if (!unknown)
            warning(l, &l->charge, now, power == NGC_POWER_BATTERY &&
                    !r->snapshot.sample.charge_valid,
                    "Battery charge unavailable; charge criteria cannot qualify",
                    "Battery charge warning cleared");
        if (r->snapshot.sample.charge_valid)
            ngc_log_message(l, NGC_PRIO_DEBUG,
                            "snapshot power=%d charge=%u.%02u%% advertised=%u battery_ms=%llu",
                            (int)power, r->snapshot.sample.charge_centi / 100u,
                            r->snapshot.sample.charge_centi % 100u, r->snapshot.published_group,
                            (unsigned long long)c->state.battery_ms);
        else
            ngc_log_message(l, NGC_PRIO_DEBUG,
                            "snapshot power=%d charge=unavailable advertised=%u battery_ms=%llu",
                            (int)power, r->snapshot.published_group,
                            (unsigned long long)c->state.battery_ms);
    }
    if (!l->reconciled && c->phase != NGC_CTRL_STARTUP && c->phase != NGC_CTRL_BLOCKED &&
        c->phase != NGC_CTRL_CLOSED) {
        ngc_log_message(l, NGC_PRIO_INFO, "startup reconciled; group=%u", c->confirmed_group);
        l->reconciled = true;
    }
    if (l->reconciled && c->confirmed_group != l->confirmed) {
        l->confirmed = c->confirmed_group;
        ngc_log_message(l, NGC_PRIO_NOTICE, "confirmed group=%u", l->confirmed);
    }
    if (r->controller == NGC_CTRL_PUBLISHED)
        ngc_log_message(l, NGC_PRIO_NOTICE, "published group=%u; awaiting readback",
                        c->publisher.current);
}
