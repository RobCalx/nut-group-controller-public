/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "runtime.h"
#include "status_record.h"
#include <upsclient.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static unsigned passed, failed;
static char *power = "OL", *charge = "100", *group = "0";
static bool stall, voltage_stall, voltage_absent, wall_clock_failure;
int __real_clock_gettime(clockid_t, struct timespec *);
int __wrap_clock_gettime(clockid_t clock, struct timespec *t)
{
    if (clock == CLOCK_REALTIME && wall_clock_failure) { errno = EIO; return -1; }
    return __real_clock_gettime(clock, t);
}
static void check(const char *label, bool ok)
{
    printf("%s: %s\n", label, ok ? "PASS" : "FAIL");
    if (ok) ++passed; else ++failed;
}
static void require(bool ok)
{
    if (!ok) { fprintf(stderr, "Runtime fixture failed\n"); exit(2); }
}
int upscli_init(int verify, const char *path, const char *name, const char *pass)
{ return verify == 0 && !path && !name && !pass; }
int upscli_cleanup(void) { return 1; }
int upscli_tryconnect(UPSCONN_t *c, const char *host, uint16_t port, int flags,
                      struct timeval *limit)
{
    (void)c;
    return !strcmp(host, "localhost") && port == 3493 && flags == 0 &&
           limit->tv_sec == 1 && limit->tv_usec == 0 ? 0 : -1;
}
int upscli_ssl(UPSCONN_t *c) { (void)c; return 0; }
int upscli_upserror(UPSCONN_t *c) { return c->error; }
int upscli_disconnect(UPSCONN_t *c) { return (c->step == 3 || c->step == 100) ? 0 : -1; }
int upscli_get(UPSCONN_t *c, size_t n, const char **q, size_t *count, char ***answer)
{
    static char *a[4];
    static char *ups[] = {"zinto", "zinto", "control"};
    static char *var[] = {"ups.status", "battery.charge", "shutdown.group"};
    if (n == 3 && !strcmp(q[2], "battery.voltage") &&
        !strcmp(q[0], "VAR") && !strcmp(q[1], "zinto") && c->step == 0) {
        c->step = 100;
        if (voltage_stall) for (;;) pause();
        if (voltage_absent) { c->error = UPSCLI_ERR_VARNOTSUPP; return -1; }
        a[0] = "VAR"; a[1] = "zinto"; a[2] = "battery.voltage"; a[3] = "27.30";
        *count = 4; *answer = a;
        return 0;
    }
    if (stall) for (;;) pause();
    int i = c->step++;
    if (i < 0 || i > 2 || n != 3 || strcmp(q[0], "VAR") ||
        strcmp(q[1], ups[i]) || strcmp(q[2], var[i])) return -1;
    a[0] = "VAR"; a[1] = ups[i]; a[2] = var[i];
    a[3] = i == 0 ? power : i == 1 ? charge : group;
    *count = 4; *answer = a;
    return 0;
}
static uint64_t now_ms(void)
{
    struct timespec t;
    require(clock_gettime(CLOCK_MONOTONIC, &t) == 0);
    return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u;
}
static void pause_ms(void)
{
    struct timespec t = { .tv_nsec = 5000000 };
    (void)nanosleep(&t, NULL);
}
static enum ngc_runtime_result collect(struct ngc_runtime *r, struct ngc_runtime_report *p)
{
    uint64_t deadline = now_ms() + 5000;
    do {
        enum ngc_runtime_result result = ngc_runtime_step(r, p);
        if (result != NGC_RUNTIME_IDLE && result != NGC_RUNTIME_STOPPING) return result;
        pause_ms();
    } while (now_ms() < deadline);
    require(false);
    return NGC_RUNTIME_FAILED;
}
static bool status_roundtrip(const struct ngc_runtime *r)
{
    struct ngc_status_record record = { .captured_ms = now_ms(),
        .pid = (uint64_t)getpid(), .start_ticks = 1 };
    unsigned char data[NGC_STATUS_RECORD_SIZE];
    struct ngc_status_record decoded;
    const struct ngc_config *cfg = &r->controller.store.config;
    return ngc_runtime_inspect(r, record.captured_ms, &record.status) &&
           ngc_status_record_encode(cfg, &record, data, sizeof data) &&
           ngc_status_record_decode(cfg, data, sizeof data, record.captured_ms,
                                    &decoded) == NGC_STATUS_RECORD_OK &&
           decoded.status.phase == record.status.phase &&
           decoded.status.evaluator.battery_ms == record.status.evaluator.battery_ms &&
           decoded.status.voltage.security == record.status.voltage.security &&
           !memcmp(decoded.status.voltage.value, record.status.voltage.value, NGC_NUT_VOLTAGE_CAPACITY) &&
           decoded.status.voltage_age_ms == record.status.voltage_age_ms &&
           decoded.status.event_age_known == record.status.event_age_known &&
           decoded.status.event_start_utc_s == record.status.event_start_utc_s &&
           decoded.status.event_age_ms == record.status.event_age_ms;
}
static bool observe(struct ngc_runtime *r, enum ngc_nut_result nut,
                    enum ngc_controller_result ctrl)
{
    struct ngc_runtime_report p;
    return collect(r, &p) == NGC_RUNTIME_OBSERVED && p.nut == nut &&
           p.controller == ctrl && status_roundtrip(r);
}
static bool file_group(int fd, unsigned g)
{
    char want[256], got[256];
    require(ngc_publish_format(g, want, sizeof want));
    int f = openat(fd, NGC_PUBLISH_FILE, O_RDONLY | O_CLOEXEC);
    require(f >= 0);
    ssize_t n = read(f, got, sizeof got);
    require(close(f) == 0);
    return n == (ssize_t)strlen(want) && !memcmp(got, want, (size_t)n);
}
static bool stop(struct ngc_runtime *r)
{
    struct ngc_runtime_report p;
    ngc_runtime_stop(r);
    return collect(r, &p) == NGC_RUNTIME_STOPPED && ngc_runtime_close(r);
}
/* Wait for start without collecting the result. Used with a deliberately stalled child. */
static bool start_pending(struct ngc_runtime *r)
{
    uint64_t deadline = now_ms() + 4000;
    struct ngc_runtime_report p;
    do {
        if (ngc_runtime_step(r, &p) != NGC_RUNTIME_IDLE) return false;
        if (r->reader.fd >= 0) return true;
        pause_ms();
    } while (now_ms() < deadline);
    return false;
}
/* Drive a spare-window diagnostic without allowing a mandatory observation. */
static bool drive_voltage(struct ngc_runtime *r, bool pending)
{
    struct ngc_runtime_report p;
    uint64_t deadline = now_ms() + 2000;
    do {
        if (ngc_runtime_step(r, &p) != NGC_RUNTIME_IDLE) return false;
        if (pending ? r->voltage_reader.fd >= 0 :
            r->voltage.security != NGC_NUT_SECURITY_UNKNOWN && r->voltage_reader.pid == 0)
            return true;
        pause_ms();
    } while (now_ms() < deadline);
    return false;
}
int main(void)
{
    char path[] = "build/ngc-runtime.XXXXXX";
    require(mkdtemp(path) != NULL);
    int root = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    require(root >= 0 && mkdirat(root, "state", 0700) == 0 &&
            mkdirat(root, "publish", 0700) == 0);
    int state = openat(root, "state", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    int pub = openat(root, "publish", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    require(state >= 0 && pub >= 0 && fchmod(pub, 02750) == 0);
    char data[256];
    require(ngc_publish_format(0, data, sizeof data));
    int file = openat(pub, NGC_PUBLISH_FILE, O_CREAT | O_EXCL | O_WRONLY, 0600);
    require(file >= 0 && fchmod(file, 0640) == 0 &&
            write(file, data, strlen(data)) == (ssize_t)strlen(data) && close(file) == 0);
    const char cfg[] = "MODE=TEST\nNUT_SERVER=localhost\nPHYSICAL_UPS=zinto\n"
                       "CONTROL_UPS=control\nINTERVAL=1\nCONNECT_TIMEOUT=1\n"
                       "QUERY_TIMEOUT=1\nRESET_DELAY=1\nGROUP 1 60 90\nGROUP 2 300 75\nGROUP 3 600 50\n";
    struct ngc_config c;
    require(ngc_config_parse(cfg, strlen(cfg), &c, NULL));
    struct ngc_runtime r = NGC_RUNTIME_INITIALIZER;
    struct ngc_runtime_report p;
    struct ngc_runtime_status v;
    check("Status refuses unopened runtime", !ngc_runtime_inspect(&r, now_ms(), &v));
    c.query_timeout_s = 0;
    check("Invalid runtime timeout refused", !ngc_runtime_open(&r, &c, state, pub, getegid(), true));
    c.query_timeout_s = 1;
    require(ngc_runtime_open(&r, &c, state, pub, getegid(), true));
    check("Independent readback deadline derived from validated intervals",
          r.controller.readback_timeout_ms == 3000);
    check("Startup does not invent an observation or confirmation",
          ngc_runtime_inspect(&r, now_ms(), &v) && v.running &&
          !v.attempt_known && !v.sample_fresh && !v.confirmed_group_known &&
          v.file_group_known && v.file_group == 0 && v.phase == NGC_CTRL_STARTUP);
    check("Fresh initial mains sample establishes durable idle",
          observe(&r, NGC_NUT_OK, NGC_CTRL_CHECKPOINTED) && file_group(pub, 0));
    check("Initial status contains fresh mains, charge and confirmed zero",
          ngc_runtime_inspect(&r, now_ms(), &v) && v.sample_fresh &&
          v.last_sample.sample.power == NGC_POWER_ONLINE &&
          v.last_sample.sample.charge_valid && v.last_sample.sample.charge_centi == 10000 &&
          v.confirmed_group_known && v.confirmed_group == 0 &&
          v.last_sample.published_group == 0 && v.evaluator.state_known &&
          v.last_sample.security == NGC_NUT_SECURITY_PLAIN && !strcmp(v.last_sample.raw_status, "OL"));
    check("Idle runtime does not repeat completed sample",
          ngc_runtime_step(&r, &p) == NGC_RUNTIME_IDLE && r.reader.fd == -1);
    check("Without a status consumer there is no optional query",
          r.voltage_reader.pid == 0 && !r.voltage_enabled && !v.voltage.value[0]);
    ngc_runtime_enable_voltage(&r);
    const uint64_t initial_query = r.next_query_ms;
    const uint64_t initial_observation = r.status_attempt_ms;
    check("Optional diagnostic runs in idle window with independent timestamp",
          drive_voltage(&r, false) && ngc_runtime_inspect(&r, now_ms(), &v) &&
          !strcmp(v.voltage.value, "27.30") &&
          v.voltage.security == NGC_NUT_SECURITY_PLAIN &&
          r.next_query_ms == initial_query && r.status_attempt_ms == initial_observation &&
          file_group(pub, 0) && status_roundtrip(&r));
    check("Diagnostic cadence is bounded and does not repeat on each step",
          r.next_voltage_ms > now_ms() + 29000u &&
          ngc_runtime_step(&r, &p) == NGC_RUNTIME_IDLE && r.voltage_reader.pid == 0);
    const uint64_t saved_query = r.next_query_ms;
    const uint64_t saved_voltage_query = r.next_voltage_ms;
    r.next_query_ms = now_ms() + 200;
    r.next_voltage_ms = 0;
    check("Short idle window is skipped without delaying mandatory scheduling",
          ngc_runtime_step(&r, &p) == NGC_RUNTIME_IDLE && r.voltage_reader.pid == 0 &&
          r.next_voltage_ms == 0);
    r.next_query_ms = saved_query;
    r.next_voltage_ms = saved_voltage_query;
    voltage_absent = true;
    r.next_voltage_ms = 0; /* make next optional attempt due without waiting 30s */
    require(drive_voltage(&r, true));
    uint64_t absent_deadline = now_ms() + 500;
    while (r.voltage_reader.fd >= 0 && now_ms() < absent_deadline) {
        require(ngc_runtime_step(&r, &p) == NGC_RUNTIME_IDLE);
        pause_ms();
    }
    check("Unsupported voltage clears old value without reporting a control observation",
          r.voltage_reader.fd == -1 && r.status_attempt_ms == initial_observation &&
          ngc_runtime_inspect(&r, now_ms(), &v) && v.sample_fresh && !v.voltage.value[0] &&
          r.next_query_ms == initial_query);
    voltage_absent = false;
    voltage_stall = true;
    r.next_voltage_ms = 0;
    require(drive_voltage(&r, true));
    check("Optional deadline leaves reserve before next mandatory query",
          r.voltage_reader.deadline_ms <= r.next_query_ms - 100u);
    r.next_query_ms = now_ms(); /* simulate mandatory poll becoming due */
    check("Due mandatory query cancels optional work without waiting for its reap",
          ngc_runtime_step(&r, &p) == NGC_RUNTIME_IDLE && r.reader.fd >= 0 &&
          r.voltage_reader.fd == -1 && r.voltage_reader.pid > 0);
    check("Mandatory sample completes normally after optional cancellation",
          observe(&r, NGC_NUT_OK, NGC_CTRL_UNCHANGED) && file_group(pub, 0));
    voltage_stall = false;
    /* Re-acquire a voltage so the later mandatory outage must clear it. */
    r.next_voltage_ms = 0;
    check("Independent voltage observation recovers after cancellation", drive_voltage(&r, false));
    /* Model a mandatory observation gap without waiting on the test clock;
     * evaluator time is untouched. Its next real sample must not revive the
     * still-young optional voltage. */
    if (r.status_attempt_ms > c.policy.max_gap_ms + 1u) {
        r.status_attempt_ms -= c.policy.max_gap_ms + 1u;
        r.next_query_ms = now_ms();
        check("First mandatory sample after a gap cannot revive old voltage",
              observe(&r, NGC_NUT_OK, NGC_CTRL_UNCHANGED) &&
              ngc_runtime_inspect(&r, now_ms(), &v) && v.sample_fresh && !v.voltage.value[0]);
    } else {
        /* CLOCK_MONOTONIC starts at boot; the normal test host has >2s
         * uptime, but allow a very early boot to reach the same condition. */
        while (now_ms() <= c.policy.max_gap_ms + 1u) pause_ms();
        r.status_attempt_ms = 0;
        r.next_query_ms = now_ms();
        check("First mandatory sample after a gap cannot revive old voltage",
              observe(&r, NGC_NUT_OK, NGC_CTRL_UNCHANGED) &&
              ngc_runtime_inspect(&r, now_ms(), &v) && v.sample_fresh && !v.voltage.value[0]);
    }
    r.next_voltage_ms = 0;
    require(drive_voltage(&r, false));
    power = "OB"; charge = "75";
    check("Scheduled independent NUT sample durably publishes group two",
          observe(&r, NGC_NUT_OK, NGC_CTRL_PUBLISHED) && file_group(pub, 2) &&
          r.controller.phase == NGC_CTRL_READBACK);
    check("New accepted event records the first observed monotonic and UTC times",
          ngc_runtime_inspect(&r, now_ms(), &v) && v.event_age_known &&
          v.event_start_utc_s > 0 && r.event_start_ms == r.status_attempt_ms &&
          v.event_age_ms >= v.evaluator.battery_ms && status_roundtrip(&r));
    const uint64_t event_start = r.event_start_ms, event_utc = r.event_start_utc_s;
    check("Status separates desired, file, advertised and confirmed group",
          ngc_runtime_inspect(&r, now_ms(), &v) && v.sample_fresh &&
          v.evaluator.current_group == 2 && v.file_group == 2 &&
          v.last_sample.published_group == 0 && v.confirmed_group == 0 &&
          !v.evaluator.battery_advancing);
    check("Publication schedules immediate readback", r.next_query_ms <= now_ms());
    charge = "50";
    check("Old advertised group cannot confirm or escalate",
          observe(&r, NGC_NUT_OK, NGC_CTRL_WAIT_READBACK) && file_group(pub, 2));
    check("Pending readback reports NUT charge without advancing counters",
          ngc_runtime_inspect(&r, now_ms(), &v) && v.sample_fresh &&
          v.last_sample.sample.charge_centi == 5000 && v.confirmed_group == 0 &&
          v.evaluator.current_group == 2 && !v.evaluator.battery_advancing);
    group = "2";
    check("Fresh matching readback permits subsequent escalation",
          observe(&r, NGC_NUT_OK, NGC_CTRL_PUBLISHED) && file_group(pub, 3));
    group = "3";
    check("Fresh new advertised group confirms publication",
          observe(&r, NGC_NUT_OK, NGC_CTRL_CONFIRMED) &&
          r.controller.confirmed_group == 3 && r.controller.phase == NGC_CTRL_READY);
    uint64_t observed_ms = r.status_attempt_ms;
    check("Status preserves exact observation age independently of scheduler ticks",
          ngc_runtime_inspect(&r, observed_ms + 100, &v) &&
          v.attempt_age_ms == 100 && v.confirmed_group == 3 &&
          v.evaluator.battery_ms == r.controller.state.battery_ms);
    check("Elapsed event age grows independently even if observations become stale",
          ngc_runtime_inspect(&r, observed_ms + c.policy.max_gap_ms + 1, &v) &&
          v.event_age_known && v.event_start_utc_s == event_utc &&
          v.event_age_ms == observed_ms + c.policy.max_gap_ms + 1 - event_start &&
          !v.sample_fresh && v.evaluator.battery_ms == r.controller.state.battery_ms);
    check("Status expires sample without extrapolating or mutating state",
          ngc_runtime_inspect(&r, observed_ms + c.policy.max_gap_ms + 1, &v) &&
          !v.sample_fresh && !v.evaluator.battery_advancing &&
          v.evaluator.battery_ms == r.controller.state.battery_ms &&
          r.status_attempt_ms == observed_ms);
    check("Status refuses reversed clock", !ngc_runtime_inspect(&r, observed_ms - 1, &v));
    stall = true;
    require(start_pending(&r));
    pid_t pid = r.reader.pid;
    bool pending = true;
    for (unsigned i = 0; i < 1000; ++i)
        pending = pending && ngc_runtime_step(&r, &p) == NGC_RUNTIME_IDLE;
    check("Pending query never becomes a synthetic failed observation",
          pending && r.reader.pid == pid && file_group(pub, 3));
    check("Pending query leaves last completed observation untouched",
          ngc_runtime_inspect(&r, now_ms(), &v) && v.nut == NGC_NUT_OK &&
          r.status_attempt_ms == observed_ms);
    check("Stalled query independently times out without resetting publication",
          observe(&r, NGC_NUT_TIMEOUT, NGC_CTRL_UNCHANGED) && file_group(pub, 3));
    check("Timeout clears current NUT sample but preserves confirmed group",
          ngc_runtime_inspect(&r, now_ms(), &v) && v.attempt_known &&
          v.nut == NGC_NUT_TIMEOUT && !v.sample_fresh &&
          !v.last_sample.sample.charge_valid && v.confirmed_group == 3 &&
          v.last_sample.security == NGC_NUT_SECURITY_UNKNOWN &&
          ngc_nut_raw_status_valid(v.last_sample.raw_status, false) && !v.voltage.value[0] &&
          !v.evaluator.battery_advancing);
    check("Failed query preserves first observation and elapsed event age",
          v.event_age_known && v.event_start_utc_s == event_utc &&
          r.event_start_ms == event_start && v.event_age_ms >= v.evaluator.battery_ms);
    stall = false;
    check("Next fresh query recovers without replay",
          observe(&r, NGC_NUT_OK, NGC_CTRL_UNCHANGED) && file_group(pub, 3));
    stall = true;
    require(start_pending(&r));
    ngc_runtime_stop(&r);
    check("Stopping runtime never advertises advancing counters",
          ngc_runtime_inspect(&r, now_ms(), &v) && !v.running &&
          !v.sample_fresh && !v.evaluator.battery_advancing);
    check("Close refuses outstanding child", !ngc_runtime_close(&r));
    check("Stop cancels and reaps child without publication", stop(&r) && file_group(pub, 3));
    stall = false;
    require(ngc_runtime_open(&r, &c, state, pub, getegid(), false));
    check("Restored group is not fresh confirmed state before startup reconciliation",
          ngc_runtime_inspect(&r, now_ms(), &v) && !v.attempt_known &&
          !v.confirmed_group_known && v.file_group == 3 && v.evaluator.current_group == 3);
    check("Restart with matching active group does not replay",
          observe(&r, NGC_NUT_OK, NGC_CTRL_UNCHANGED) && file_group(pub, 3));
    check("Restored active event never invents first observation or age",
          ngc_runtime_inspect(&r, now_ms(), &v) && v.evaluator.event_active &&
          !v.event_age_known && !v.event_start_utc_s && !v.event_age_ms && status_roundtrip(&r));
    group = "1";
    check("Unexpected server group blocks runtime without changing file",
          collect(&r, &p) == NGC_RUNTIME_FAILED && r.controller.phase == NGC_CTRL_BLOCKED &&
          file_group(pub, 3));
    check("Blocked runtime retains diagnostic mismatch but no current group authority",
          ngc_runtime_inspect(&r, now_ms(), &v) && !v.running && !v.sample_fresh &&
          v.phase == NGC_CTRL_BLOCKED && v.fault == NGC_CTRL_RECONCILE &&
          v.nut == NGC_NUT_OK && v.last_sample.published_group == 1 &&
          !v.file_group_known && !v.confirmed_group_known &&
          !v.evaluator.battery_advancing);
    check("Actual blocked runtime can be encoded for diagnostic inspection", status_roundtrip(&r));
    check("Blocked runtime stops new queries", ngc_runtime_step(&r, &p) == NGC_RUNTIME_FAILED);
    check("Stopped runtime releases locks", stop(&r) &&
          ngc_runtime_open(&r, &c, state, pub, getegid(), false));
    group = "3";
    require(observe(&r, NGC_NUT_OK, NGC_CTRL_UNCHANGED));
    ngc_runtime_enable_voltage(&r);
    voltage_stall = true;
    require(drive_voltage(&r, true));
    check("Shutdown also cancels and reaps pending optional reader",
          stop(&r) && r.voltage_reader.pid == 0 && r.voltage_reader.fd == -1);
    require(ngc_runtime_open(&r, &c, state, pub, getegid(), false));
    power = "OL"; charge = "100"; group = "3";
    require(observe(&r, NGC_NUT_OK, NGC_CTRL_UNCHANGED));
    bool reset = false;
    for (unsigned i = 0; i < 4 && !reset; ++i) {
        require(collect(&r, &p) == NGC_RUNTIME_OBSERVED && p.nut == NGC_NUT_OK);
        reset = p.controller == NGC_CTRL_PUBLISHED;
    }
    group = "0";
    check("Confirmed continuous mains reset leaves no active event date or age",
          reset && observe(&r, NGC_NUT_OK, NGC_CTRL_CONFIRMED) &&
          ngc_runtime_inspect(&r, now_ms(), &v) && !v.evaluator.event_active &&
          !v.event_age_known && !v.event_start_utc_s && !v.event_age_ms && file_group(pub, 0));
    wall_clock_failure = true;
    power = "OB";
    check("Civil clock failure cannot prevent a new incident or monotonic age",
          observe(&r, NGC_NUT_OK, NGC_CTRL_CHECKPOINTED) &&
          ngc_runtime_inspect(&r, now_ms(), &v) && v.evaluator.event_active &&
          v.event_age_known && !v.event_start_utc_s && r.event_start_ms > event_start &&
          file_group(pub, 0) && status_roundtrip(&r));
    wall_clock_failure = false;
    require(stop(&r));
    require(unlinkat(state, NGC_STORE_RECORD, 0) == 0 &&
            unlinkat(state, NGC_STORE_LOCK, 0) == 0 &&
            unlinkat(pub, NGC_PUBLISH_FILE, 0) == 0 &&
            unlinkat(pub, NGC_PUBLISH_LOCK, 0) == 0);
    require(close(state) == 0 && close(pub) == 0 &&
            unlinkat(root, "state", AT_REMOVEDIR) == 0 &&
            unlinkat(root, "publish", AT_REMOVEDIR) == 0 &&
            close(root) == 0 && rmdir(path) == 0);
    printf("Runtime summary: %u passed, %u failed\n", passed, failed);
    return failed ? 1 : 0;
}
