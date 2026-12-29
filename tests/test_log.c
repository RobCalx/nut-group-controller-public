/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "log.h"
#include <stdio.h>
#include <string.h>

static unsigned passed, failed;
struct capture {
    unsigned count[8];
    unsigned total;
    char last[256];
    enum ngc_priority priority;
};
static void check(const char *label, bool ok)
{
    printf("%s: %s\n", label, ok ? "PASS" : "FAIL");
    if (ok) ++passed; else ++failed;
}
static void sink(void *context, enum ngc_priority p, const char *message)
{
    struct capture *c = context;
    ++c->total;
    ++c->count[p];
    c->priority = p;
    (void)snprintf(c->last, sizeof c->last, "%s", message);
}
static bool init(struct ngc_log *l, struct capture *c, enum ngc_log_level level)
{
    *c = (struct capture){0};
    struct ngc_config cfg = { .log_level = level, .log_repeat_s = 300 };
    return ngc_log_init(l, &cfg, sink, c);
}
static void all(struct ngc_log *l)
{
    for (int p = 3; p <= 7; ++p)
        ngc_log_message(l, (enum ngc_priority)p, "message %d", p);
}
int main(void)
{
    struct capture c;
    struct ngc_log l;
    check("Invalid logger arguments rejected", !ngc_log_init(NULL, NULL, NULL, NULL) &&
          !ngc_log_init(&l, NULL, sink, &c));
    struct ngc_config bad = { .log_level = NGC_LOG_INFO };
    check("Zero repeat refused", !ngc_log_init(&l, &bad, sink, &c));
    bad.log_repeat_s = 86401;
    check("Excessive repeat refused", !ngc_log_init(&l, &bad, sink, &c));
    bad.log_repeat_s = 1; bad.log_level = (enum ngc_log_level)99;
    check("Unknown level refused", !ngc_log_init(&l, &bad, sink, &c));

    check("ERROR logger initialises", init(&l, &c, NGC_LOG_ERROR));
    all(&l);
    check("ERROR emits only priority 3", c.total == 1 && c.count[3] == 1);
    check("WARNING logger initialises", init(&l, &c, NGC_LOG_WARNING));
    all(&l);
    check("WARNING emits priorities 3 and 4", c.total == 2 && c.count[3] == 1 && c.count[4] == 1);
    check("INFO logger initialises", init(&l, &c, NGC_LOG_INFO));
    all(&l);
    check("INFO includes NOTICE, no DEBUG", c.total == 4 && c.count[5] == 1 &&
          c.count[6] == 1 && c.count[7] == 0);
    check("DEBUG logger initialises", init(&l, &c, NGC_LOG_DEBUG));
    all(&l);
    check("DEBUG emits all five priorities", c.total == 5 && c.count[7] == 1);
    ngc_log_message(&l, NGC_PRIO_WARNING, "%s", "a\nb\rc\td");
    check("Control characters cannot create injected log lines", !strcmp(c.last, "a?b?c?d"));
    char big[300]; memset(big, 'x', sizeof big - 1); big[sizeof big - 1] = 0;
    unsigned old = c.total;
    ngc_log_message(&l, NGC_PRIO_ERROR, "%s", big);
    check("Oversized log record not partially emitted", c.total == old);
    check("Stable fault diagnostics", !strcmp(ngc_log_fault(NGC_CTRL_RECONCILE), "reconciliation mismatch") &&
          !strcmp(ngc_log_fault(NGC_CTRL_TIMEOUT), "readback deadline"));

    (void)init(&l, &c, NGC_LOG_INFO);
    struct ngc_controller ctrl = NGC_CONTROLLER_INITIALIZER;
    ctrl.phase = NGC_CTRL_STARTUP;
    struct ngc_runtime_report r = { .nut = NGC_NUT_PENDING };
    ngc_log_observe(&l, 0, &r, &ctrl);
    check("Pending query never logs an outage", c.total == 0);
    r.nut = NGC_NUT_TIMEOUT;
    ngc_log_observe(&l, 1000, &r, &ctrl);
    check("First timeout logged immediately at WARNING", c.total == 1 && c.priority == NGC_PRIO_WARNING &&
          strstr(c.last, "timeout") != NULL);
    for (uint64_t t = 1001; t < 301000; t += 1000) ngc_log_observe(&l, t, &r, &ctrl);
    ngc_log_observe(&l, 300999, &r, &ctrl);
    check("Repeated outages suppressed before configured deadline", c.total == 1);
    ngc_log_observe(&l, 301000, &r, &ctrl);
    check("Outage repeats at exact 300 seconds", c.total == 2);
    ngc_log_observe(&l, 1, &r, &ctrl);
    check("Clock regression cannot cause repeat overflow", c.total == 2);
    r.nut = NGC_NUT_OK;
    r.snapshot.sample.power = NGC_POWER_UNKNOWN;
    ngc_log_observe(&l, 302000, &r, &ctrl);
    check("Communication recovery and unknown status separately reported",
          c.count[NGC_PRIO_NOTICE] == 1 && c.count[NGC_PRIO_WARNING] == 3 &&
          !strcmp(c.last, "UPS power status uncertain"));
    r.nut = NGC_NUT_ERROR;
    ngc_log_observe(&l, 302001, &r, &ctrl);
    check("New outage logs immediately without clearing power warning",
          c.count[NGC_PRIO_WARNING] == 4 && l.power.active);
    r.nut = NGC_NUT_OK;
    r.snapshot.sample.power = NGC_POWER_BATTERY;
    r.snapshot.sample.charge_valid = false;
    ctrl.phase = NGC_CTRL_READY;
    ngc_log_observe(&l, 302002, &r, &ctrl);
    check("Battery observation clears power warning and logs independent missing charge",
          !l.power.active && l.charge.active && l.reconciled &&
          c.count[NGC_PRIO_NOTICE] == 3 && c.count[NGC_PRIO_WARNING] == 5);
    old = c.total;
    ngc_log_observe(&l, 302003, &r, &ctrl);
    check("Unchanged battery and missing charge silent at INFO", c.total == old);
    ngc_log_observe(&l, 602002, &r, &ctrl);
    check("Missing charge repeats independently", c.total == old + 1 &&
          strstr(c.last, "charge unavailable") != NULL);
    r.snapshot.sample.power = NGC_POWER_UNKNOWN;
    ngc_log_observe(&l, 602003, &r, &ctrl);
    check("Uncertain status cannot clear charge warning", l.charge.active && l.power.active);
    r.snapshot.sample.power = NGC_POWER_BATTERY;
    r.snapshot.sample.charge_valid = true;
    r.snapshot.sample.charge_centi = 7501;
    ctrl.phase = NGC_CTRL_READBACK;
    ctrl.publisher.current = 2;
    r.controller = NGC_CTRL_PUBLISHED;
    ngc_log_observe(&l, 602004, &r, &ctrl);
    check("Recovered charge and publication logged at NOTICE",
          !l.charge.active && !l.power.active && c.priority == NGC_PRIO_NOTICE &&
          !strcmp(c.last, "published group=2; awaiting readback"));
    ctrl.phase = NGC_CTRL_READY;
    ctrl.confirmed_group = 2;
    r.controller = NGC_CTRL_CONFIRMED;
    ngc_log_observe(&l, 602005, &r, &ctrl);
    check("Matching readback logs confirmation", !strcmp(c.last, "confirmed group=2"));
    old = c.total;
    ngc_log_observe(&l, 602006, &r, &ctrl);
    check("Same confirmed group never logged repeatedly", c.total == old);
    r.snapshot.sample.power = NGC_POWER_ONLINE;
    ngc_log_observe(&l, 602007, &r, &ctrl);
    check("Mains transition logs once", !strcmp(c.last, "UPS reports mains power"));
    ctrl.confirmed_group = 0;
    ngc_log_observe(&l, 902007, &r, &ctrl);
    check("Confirmed reset to zero logged", c.priority == NGC_PRIO_NOTICE &&
          !strcmp(c.last, "confirmed group=0"));
    (void)init(&l, &c, NGC_LOG_DEBUG);
    r.snapshot.sample.power = NGC_POWER_BATTERY;
    ctrl.phase = NGC_CTRL_STARTUP;
    ngc_log_observe(&l, 0, &r, &ctrl);
    check("DEBUG snapshot uses fixed-point charge", c.count[NGC_PRIO_DEBUG] == 1 &&
          strstr(c.last, "charge=75.01%") != NULL);
    r.snapshot.sample.charge_valid = false;
    ngc_log_observe(&l, 1, &r, &ctrl);
    check("DEBUG missing charge not printed as zero", strstr(c.last, "charge=unavailable") != NULL);
    (void)init(&l, &c, NGC_LOG_WARNING);
    r.snapshot.sample.charge_valid = true;
    ngc_log_observe(&l, UINT64_MAX - 100, &r, &ctrl);
    r.nut = NGC_NUT_ERROR;
    ngc_log_observe(&l, UINT64_MAX - 99, &r, &ctrl);
    ngc_log_observe(&l, UINT64_MAX, &r, &ctrl);
    check("Maximum monotonic time cannot wrap repeat interval", c.total == 1);
    printf("Logging summary: %u passed, %u failed\n", passed, failed);
    return failed ? 1 : 0;
}
