/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "nut.h"
#include "nut_transport.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static unsigned passed, failed, init_calls;
static int inherited = -1;
static enum { VALID, MISSING_CHARGE, BAD_CHARGE, BAD_GROUP, STALE, WRONG_DEVICE,
              WRONG_LENGTH, CONNECT_FAIL, INIT_FAIL, DISCONNECT_FAIL,
              STALL, DIE, UNKNOWN, CLEANUP_FAIL, BATTERY_OFF, ONLINE_OFF, UNEXPECTED_TLS, CHANGED_TLS,
              VOLTAGE_OK, VOLTAGE_ABSENT, VOLTAGE_BAD, VOLTAGE_STALL,
              VOLTAGE_WRONG_DEVICE, VOLTAGE_WRONG_VAR, VOLTAGE_TLS_CHANGE } scenario;
static void check(const char *label, bool ok)
{
    printf("%s: %s\n", label, ok ? "PASS" : "FAIL");
    if (ok) ++passed; else ++failed;
}
int upscli_init(int verify, const char *path, const char *name, const char *pass)
{
    ++init_calls;
    if (inherited >= 0 && (fcntl(inherited, F_GETFD) != -1 || errno != EBADF))
        return 0;
    return scenario != INIT_FAIL && verify == 0 && !path && !name && !pass;
}
int upscli_cleanup(void) { return scenario == CLEANUP_FAIL ? 0 : 1; }
int upscli_tryconnect(UPSCONN_t *c, const char *host, uint16_t port, int flags,
                      struct timeval *limit)
{
    (void)c;
    return scenario != CONNECT_FAIL && strcmp(host, "localhost") == 0 &&
           port == 3493 && flags == 0 && limit->tv_sec == 2 && limit->tv_usec == 0 ? 0 : -1;
}
int upscli_ssl(UPSCONN_t *c) { return scenario == UNEXPECTED_TLS ||
    ((scenario == CHANGED_TLS && c->step == 3) ||
     (scenario == VOLTAGE_TLS_CHANGE && c->step == 100)) ? 1 : 0; }
int upscli_upserror(UPSCONN_t *c) { return c->error; }
int upscli_disconnect(UPSCONN_t *c)
{
    return (c->step == 3 || c->step == 100) && scenario != DISCONNECT_FAIL ? 0 : -1;
}
int upscli_get(UPSCONN_t *c, size_t n, const char **q, size_t *count, char ***answer)
{
    static char *a[4];
    static const char *const ups[] = {"zinto", "zinto", "control"};
    static const char *const var[] = {"ups.status", "battery.charge", "shutdown.group"};
    if (n == 3 && !strcmp(q[2], "battery.voltage")) {
        if (c->step != 0 || strcmp(q[0], "VAR") || strcmp(q[1], "zinto")) return -1;
        c->step = 100;
        if (scenario == VOLTAGE_STALL) for (;;) pause();
        if (scenario == VOLTAGE_ABSENT) { c->error = UPSCLI_ERR_VARNOTSUPP; return -1; }
        a[0] = "VAR";
        a[1] = scenario == VOLTAGE_WRONG_DEVICE ? "control" : "zinto";
        a[2] = scenario == VOLTAGE_WRONG_VAR ? "battery.charge" : "battery.voltage";
        a[3] = scenario == VOLTAGE_BAD ? "27.3V" : "27.30";
        *count = 4;
        *answer = a;
        return 0;
    }
    if (scenario == STALL) for (;;) pause();
    if (scenario == DIE) _exit(17);
    int i = c->step++;
    if (i < 0 || i > 2 || n != 3 || strcmp(q[0], "VAR") ||
        strcmp(q[1], ups[i]) || strcmp(q[2], var[i]))
        return -1;
    if (i == 1 && (scenario == MISSING_CHARGE || scenario == STALE)) {
        c->error = scenario == MISSING_CHARGE ? UPSCLI_ERR_VARNOTSUPP : 10;
        return -1;
    }
    a[0] = "VAR";
    a[1] = i == 2 ? "control" : "zinto";
    a[2] = i == 0 ? "ups.status" : i == 1 ? "battery.charge" : "shutdown.group";
    a[3] = i == 0 ? (scenario == UNKNOWN ? "OL OB" :
                        scenario == BATTERY_OFF ? "OB OFF" :
                        scenario == ONLINE_OFF ? "OL OFF" : "OB LB") :
           i == 1 ? (scenario == BAD_CHARGE ? "NaN" : "75.001") :
           scenario == BAD_GROUP ? "256" : "2";
    if (scenario == WRONG_DEVICE && i == 2) a[1] = "other";
    *count = scenario == WRONG_LENGTH ? 3u : 4u;
    *answer = a;
    return 0;
}

static void pause_ms(void)
{
    struct timespec t = { .tv_nsec = 1000000 };
    (void)nanosleep(&t, NULL);
}
static bool reap(struct ngc_nut_reader *r)
{
    for (unsigned i = 0; i < 2000; ++i) {
        int n = ngc_nut_reap(r);
        if (n != 0) return n == 1;
        pause_ms();
    }
    return false;
}
static enum ngc_nut_result collect(struct ngc_nut_reader *r, struct ngc_nut_snapshot *s)
{
    for (unsigned i = 0; i < 3000; ++i) {
        enum ngc_nut_result n = ngc_nut_poll(r, s);
        if (n != NGC_NUT_PENDING) return n;
        pause_ms();
    }
    ngc_nut_cancel(r);
    return NGC_NUT_ERROR;
}
static void run(const struct ngc_config *c, const char *label, int mode,
                enum ngc_nut_result expected, enum ngc_power power, bool charge)
{
    struct ngc_nut_reader r = NGC_NUT_READER_INITIALIZER;
    struct ngc_nut_snapshot s = {0};
    scenario = mode;
    bool started = ngc_nut_start(&r, c);
    enum ngc_nut_result got = started ? collect(&r, &s) : NGC_NUT_ERROR;
    bool clean = reap(&r);
    check(label, started && got == expected && clean &&
          s.sample.power == power && s.sample.charge_valid == charge &&
          s.published_group == (expected == NGC_NUT_OK ? 2u : 0u) &&
          s.security == (expected == NGC_NUT_OK ? NGC_NUT_SECURITY_PLAIN : NGC_NUT_SECURITY_UNKNOWN) &&
          (expected == NGC_NUT_OK
           ? !strcmp(s.raw_status, mode == UNKNOWN ? "OL OB" :
                     mode == BATTERY_OFF ? "OB OFF" : mode == ONLINE_OFF ? "OL OFF" : "OB LB")
           : ngc_nut_raw_status_valid(s.raw_status, false)));
}

static enum ngc_nut_result collect_voltage(struct ngc_nut_reader *r, struct ngc_nut_voltage *v)
{
    for (unsigned i = 0; i < 3000; ++i) {
        enum ngc_nut_result n = ngc_nut_voltage_poll(r, v);
        if (n != NGC_NUT_PENDING) return n;
        pause_ms();
    }
    ngc_nut_cancel(r);
    return NGC_NUT_ERROR;
}

static void voltage_case(const struct ngc_config *c, const char *label, int mode,
                          enum ngc_nut_result expected)
{
    struct ngc_nut_reader r = NGC_NUT_READER_INITIALIZER;
    struct ngc_nut_voltage v = {0};
    scenario = mode;
    bool started = ngc_nut_voltage_start(&r, c);
    enum ngc_nut_result got = started ? collect_voltage(&r, &v) : NGC_NUT_ERROR;
    bool clean = reap(&r);
    const char zero[NGC_NUT_VOLTAGE_CAPACITY] = {0};
    check(label, started && got == expected && clean &&
          (expected == NGC_NUT_OK ?
           v.security == NGC_NUT_SECURITY_PLAIN && !strcmp(v.value, "27.30") :
           v.security == NGC_NUT_SECURITY_UNKNOWN && !memcmp(v.value, zero, sizeof zero)));
}

int main(void)
{
    UPSCONN_t conn = {0};
    struct timeval limit = {.tv_sec = 2};
    check("Unqualified backend refuses strict TLS before library initialisation",
          !ngc_nut_tls_supported() &&
          ngc_nut_connect(&conn, "localhost", 3493, &limit, true, "sql:/unused") ==
              NGC_NUT_CONNECT_ERROR && init_calls == 0);
    struct ngc_nut_snapshot s = {0};
    check("Online status with charging", ngc_nut_parse("OL CHRG", "100.0", "0", &s) &&
          s.sample.power == NGC_POWER_ONLINE && s.sample.charge_centi == 10000);
    check("Value parser cannot assert transport evidence", s.security == NGC_NUT_SECURITY_UNKNOWN);
    check("Battery and low battery flags", ngc_nut_parse("OB LB", "75.00", "255", &s) &&
          s.sample.power == NGC_POWER_BATTERY && s.sample.charge_centi == 7500 &&
          s.published_group == 255);
    check("Unknown extra status token tolerated", ngc_nut_parse("OL FUTURE", "99", "0", &s) &&
          s.sample.power == NGC_POWER_ONLINE);
    const char *uncertain[] = {"OL OB", "LB", "WAIT", "OL OFF", "OB OFF", "OB LB OFF", "OFF", "OB CAL", "OL BYPASS", "OL FSD"};
    bool all = true;
    for (size_t i = 0; i < sizeof uncertain / sizeof uncertain[0]; ++i)
        all = all && ngc_nut_parse(uncertain[i], "75", "2", &s) &&
              s.sample.power == NGC_POWER_UNKNOWN;
    check("Ambiguous, calibration, bypass and shutdown statuses cannot prove recovery", all);
    check("Opt-in OB OFF is battery",
          ngc_nut_parse_with_policy("OB OFF", "75", "2", true, &s) &&
          s.sample.power == NGC_POWER_BATTERY);
    check("Opt-in OB LB OFF remains battery at an exact charge threshold",
          ngc_nut_parse_with_policy("OB LB OFF", "75", "2", true, &s) &&
          s.sample.power == NGC_POWER_BATTERY && s.sample.charge_centi == 7500);
    check("Opt-in OL OFF is online",
          ngc_nut_parse_with_policy("OFF OL", "100", "2", true, &s) &&
          s.sample.power == NGC_POWER_ONLINE);
    const char *still_uncertain[] = {"OFF", "OL OB OFF", "OB OFF WAIT", "OL OFF CAL",
                                    "OB OFF BYPASS", "OL OFF FSD"};
    all = true;
    for (size_t i = 0; i < sizeof still_uncertain / sizeof still_uncertain[0]; ++i)
        all = all && ngc_nut_parse_with_policy(still_uncertain[i], "75", "2", true, &s) &&
              s.sample.power == NGC_POWER_UNKNOWN;
    check("Opt-in never invents power or overrides other uncertainty", all);
    check("Opt-in OB OFF FSD remains battery",
          ngc_nut_parse_with_policy("OB OFF FSD", "50", "2", true, &s) &&
          s.sample.power == NGC_POWER_BATTERY);
    check("Battery FSD remains battery without taking over native emergency path",
          ngc_nut_parse("OB FSD", "50", "2", &s) && s.sample.power == NGC_POWER_BATTERY);
    check("Extra precision rounds upward, not premature threshold", ngc_nut_parse("OB", "75.001", "0", &s) &&
          s.sample.charge_centi == 7501);
    check("Exact trailing zeros preserved", ngc_nut_parse("OB", "75.00000", "0", &s) &&
          s.sample.charge_centi == 7500);
    check("Real zero charge valid", ngc_nut_parse("OB", "0.0", "0", &s) &&
          s.sample.charge_valid && s.sample.charge_centi == 0);
    const char *bad_charge[] = {NULL, "", "NaN", "-1", "+0", "1e2", "75,2", "100.0001", "101", "75.", " 0"};
    all = true;
    for (size_t i = 0; i < sizeof bad_charge / sizeof bad_charge[0]; ++i)
        all = all && ngc_nut_parse("OB", bad_charge[i], "2", &s) &&
              !s.sample.charge_valid && s.sample.charge_centi == 0 &&
              s.sample.power == NGC_POWER_BATTERY;
    check("Invalid or missing charge never becomes zero charge", all);
    const char *bad_group[] = {NULL, "", "-1", "+0", "1.0", "256", "2x", "2 3", "999999999999999999"};
    all = true;
    for (size_t i = 0; i < sizeof bad_group / sizeof bad_group[0]; ++i)
        all = all && !ngc_nut_parse("OB", "75", bad_group[i], &s) &&
              s.sample.power == NGC_POWER_UNKNOWN;
    check("Invalid published group rejects complete snapshot", all);
    check("Raw status retains original order and spaces with OFF policy",
          ngc_nut_parse_with_policy("  OFF OB  LB ", "75", "2", true, &s) &&
          !strcmp(s.raw_status, "  OFF OB  LB ") && s.sample.power == NGC_POWER_BATTERY &&
          ngc_nut_raw_status_matches(s.raw_status, true, NGC_POWER_BATTERY) &&
          !ngc_nut_raw_status_matches(s.raw_status, false, NGC_POWER_BATTERY));
    char maximum[NGC_NUT_STATUS_CAPACITY + 1u];
    memset(maximum, 'X', sizeof maximum);
    maximum[NGC_NUT_STATUS_CAPACITY - 1u] = 0;
    check("Raw status accepts full bounded string without truncation",
          ngc_nut_parse(maximum, "75", "2", &s) &&
          strlen(s.raw_status) == NGC_NUT_STATUS_CAPACITY - 1u);
    maximum[NGC_NUT_STATUS_CAPACITY - 1u] = 'X';
    maximum[NGC_NUT_STATUS_CAPACITY] = 0;
    check("Oversized raw status rejected without partial output",
          !ngc_nut_parse(maximum, "75", "2", &s) && ngc_nut_raw_status_valid(s.raw_status, false));
    check("Control characters in status refused", !ngc_nut_parse("OL\tOB", "75", "2", &s));
    check("Empty status refused", !ngc_nut_parse("", "75", "2", &s));
    check("NULL output refused", !ngc_nut_parse("OL", "75", "2", NULL));

    const char cfg[] = "NUT_SERVER=localhost\nPHYSICAL_UPS=zinto\nCONTROL_UPS=control\n"
                       "MODE=TEST\nCONNECT_TIMEOUT=2\nQUERY_TIMEOUT=1\nGROUP 2 300 75\n";
    struct ngc_config c = {0};
    if (!ngc_config_parse(cfg, strlen(cfg), &c, NULL)) return 2;
    struct ngc_nut_reader r = NGC_NUT_READER_INITIALIZER;
    struct ngc_config wrong = c;
    wrong.transport = (enum ngc_transport)1;
    check("Unsupported transport refused before fork", !ngc_nut_start(&r, &wrong));
    strcpy(wrong.certpath, "/etc/nut/client-db");
    check("Qualified TLS syntax cannot use unsupported fake backend",
          !ngc_nut_start(&r, &wrong) && r.pid == 0 && r.fd == -1);
    wrong = c;
    strcpy(wrong.control_ups, "control\n");
    check("Malformed query identity refused", !ngc_nut_start(&r, &wrong));
    int pipefd[2];
    if (pipe(pipefd) != 0) return 2;
    inherited = pipefd[0];
    run(&c, "Exact read-only requests, connect timeout, descriptor isolation", VALID, NGC_NUT_OK, NGC_POWER_BATTERY, true);
    close(pipefd[0]); close(pipefd[1]); inherited = -1;
    run(&c, "Unsupported charge still allows time-only observation", MISSING_CHARGE, NGC_NUT_OK, NGC_POWER_BATTERY, false);
    run(&c, "Malformed charge remains unavailable", BAD_CHARGE, NGC_NUT_OK, NGC_POWER_BATTERY, false);
    run(&c, "Invalid control group rejected", BAD_GROUP, NGC_NUT_ERROR, NGC_POWER_UNKNOWN, false);
    run(&c, "Stale charge response invalidates snapshot", STALE, NGC_NUT_ERROR, NGC_POWER_UNKNOWN, false);
    run(&c, "Wrong response device rejected", WRONG_DEVICE, NGC_NUT_ERROR, NGC_POWER_UNKNOWN, false);
    run(&c, "Wrong response length rejected", WRONG_LENGTH, NGC_NUT_ERROR, NGC_POWER_UNKNOWN, false);
    run(&c, "Unexpected encrypted connection refused in PLAIN", UNEXPECTED_TLS, NGC_NUT_ERROR, NGC_POWER_UNKNOWN, false);
    run(&c, "Unexpected TLS after GET invalidates complete observation", CHANGED_TLS, NGC_NUT_ERROR, NGC_POWER_UNKNOWN, false);
    run(&c, "Connect failure rejected", CONNECT_FAIL, NGC_NUT_ERROR, NGC_POWER_UNKNOWN, false);
    run(&c, "Library initialisation failure rejected", INIT_FAIL, NGC_NUT_ERROR, NGC_POWER_UNKNOWN, false);
    run(&c, "Disconnect failure rejected", DISCONNECT_FAIL, NGC_NUT_ERROR, NGC_POWER_UNKNOWN, false);
    run(&c, "Cleanup failure rejected", CLEANUP_FAIL, NGC_NUT_ERROR, NGC_POWER_UNKNOWN, false);
    run(&c, "Unexpected child exit without packet", DIE, NGC_NUT_ERROR, NGC_POWER_UNKNOWN, false);
    run(&c, "Ambiguous power delivered as unknown", UNKNOWN, NGC_NUT_OK, NGC_POWER_UNKNOWN, true);
    run(&c, "Default reader preserves OB OFF uncertainty", BATTERY_OFF, NGC_NUT_OK, NGC_POWER_UNKNOWN, true);
    struct ngc_config compat = c;
    compat.ignore_off_status = true;
    run(&compat, "Opt-in reaches isolated worker for OB OFF", BATTERY_OFF, NGC_NUT_OK, NGC_POWER_BATTERY, true);
    run(&compat, "Opt-in reaches isolated worker for OL OFF", ONLINE_OFF, NGC_NUT_OK, NGC_POWER_ONLINE, true);
    run(&c, "Stalled query times out and child reaped", STALL, NGC_NUT_TIMEOUT, NGC_POWER_UNKNOWN, false);
    scenario = STALL;
    bool started = ngc_nut_start(&r, &c);
    all = started && !ngc_nut_start(&r, &c) && ngc_nut_reap(&r) == -1;
    for (unsigned i = 0; i < 1000; ++i)
        all = all && ngc_nut_poll(&r, &s) == NGC_NUT_PENDING;
    check("One outstanding query, 1000 nonblocking polls", all);
    ngc_nut_cancel(&r);
    check("Cancelled child reaped", reap(&r));
    scenario = VALID;
    check("Fresh query after cancellation", ngc_nut_start(&r, &c) &&
          collect(&r, &s) == NGC_NUT_OK && s.sample.charge_centi == 7501);
    check("Completed observation cannot replay", ngc_nut_poll(&r, &s) == NGC_NUT_ERROR &&
          s.sample.power == NGC_POWER_UNKNOWN && reap(&r));
    /* Simulate a child packet that claims different security from the
     * request. The parent must independently reject it, regardless of
     * the otherwise valid sample. The reader fields are private in use. */
    if (!ngc_nut_start(&r, &c)) return 2;
    r.expected_transport = NGC_TRANSPORT_TLS_REQUIRED;
    check("Parent rejects transport mismatch in worker packet",
          collect(&r, &s) == NGC_NUT_ERROR && s.security == NGC_NUT_SECURITY_UNKNOWN &&
          s.sample.power == NGC_POWER_UNKNOWN && reap(&r));
    const char good_voltage[][NGC_NUT_VOLTAGE_CAPACITY] = {"0", "24", "27.300", "0.001", "001.2"};
    const char bad_voltage[][NGC_NUT_VOLTAGE_CAPACITY] = {"", "-1", "+1", ".5", "1.", "1e2",
        "NaN", "inf", "1,2", " 12", "12 ", "12V", "12\t", "1.2.3"};
    all = true;
    for (size_t i = 0; i < sizeof good_voltage / sizeof good_voltage[0]; ++i)
        all = all && ngc_nut_voltage_valid(good_voltage[i]);
    check("Voltage accepts bounded unsigned decimal text without rounding", all);
    all = true;
    for (size_t i = 0; i < sizeof bad_voltage / sizeof bad_voltage[0]; ++i)
        all = all && !ngc_nut_voltage_valid(bad_voltage[i]);
    check("Voltage rejects malformed, nondecimal and unsafe values", all);
    char invalid_voltage[NGC_NUT_VOLTAGE_CAPACITY] = {'1', 0, '2'};
    check("Voltage rejects nonzero padding", !ngc_nut_voltage_valid(invalid_voltage));
    memset(invalid_voltage, '9', sizeof invalid_voltage);
    check("Voltage rejects unterminated values", !ngc_nut_voltage_valid(invalid_voltage));
    invalid_voltage[sizeof invalid_voltage - 1] = 0;
    check("Voltage accepts full bounded value without truncation", ngc_nut_voltage_valid(invalid_voltage));
    voltage_case(&c, "Voltage worker reads exact physical voltage", VOLTAGE_OK, NGC_NUT_OK);
    voltage_case(&c, "Unsupported voltage is unavailable", VOLTAGE_ABSENT, NGC_NUT_ERROR);
    voltage_case(&c, "Malformed voltage is unavailable", VOLTAGE_BAD, NGC_NUT_ERROR);
    voltage_case(&c, "Wrong voltage device is refused", VOLTAGE_WRONG_DEVICE, NGC_NUT_ERROR);
    voltage_case(&c, "Wrong voltage variable is refused", VOLTAGE_WRONG_VAR, NGC_NUT_ERROR);
    voltage_case(&c, "Voltage transport change is refused", VOLTAGE_TLS_CHANGE, NGC_NUT_ERROR);
    voltage_case(&c, "Stalled voltage is cancelled at its own deadline", VOLTAGE_STALL, NGC_NUT_TIMEOUT);

    struct ngc_nut_reader diagnostic = NGC_NUT_READER_INITIALIZER;
    struct ngc_nut_voltage v = {0};
    scenario = VOLTAGE_STALL;
    if (!ngc_nut_voltage_start(&diagnostic, &c)) return 2;
    check("Mandatory API cannot consume a voltage packet",
          ngc_nut_poll(&diagnostic, &s) == NGC_NUT_ERROR && diagnostic.fd >= 0);
    if (!ngc_nut_start(&r, &c)) return 2;
    check("Voltage API cannot consume a mandatory packet",
          ngc_nut_voltage_poll(&r, &v) == NGC_NUT_ERROR && r.fd >= 0);
    check("Stalled diagnostic does not gate independent mandatory observation",
          collect(&r, &s) == NGC_NUT_OK && s.sample.power == NGC_POWER_BATTERY &&
          reap(&r) && diagnostic.fd >= 0);
    ngc_nut_cancel(&diagnostic);
    check("Diagnostic cancellation reaps independently", reap(&diagnostic));
    scenario = VOLTAGE_OK;
    if (!ngc_nut_voltage_start(&diagnostic, &c)) return 2;
    diagnostic.expected_transport = NGC_TRANSPORT_TLS_REQUIRED;
    check("Parent rejects wrong voltage transport independently",
          collect_voltage(&diagnostic, &v) == NGC_NUT_ERROR &&
          v.security == NGC_NUT_SECURITY_UNKNOWN && !v.value[0] && reap(&diagnostic));
    struct ngc_group group = {0};
    check("Parsed exact 75 percent triggers evaluator",
          ngc_group_init(&group, &c.policy) &&
          ngc_nut_parse("OB", "75.00", "0", &s) &&
          ngc_group_step(&group, 0, s.sample) == NGC_STEP_RAISED &&
          group.current == 2);
    check("Greater-than-threshold precision cannot trigger early",
          ngc_group_init(&group, &c.policy) &&
          ngc_nut_parse("OB", "75.001", "0", &s) &&
          ngc_group_step(&group, 0, s.sample) == NGC_STEP_UNCHANGED &&
          group.current == 0);
    check("Opt-in real reported OB OFF reaches charge rule",
          ngc_group_init(&group, &c.policy) &&
          ngc_nut_parse_with_policy("OB OFF", "75.00", "0", true, &s) &&
          ngc_group_step(&group, 0, s.sample) == NGC_STEP_RAISED &&
          group.current == 2);
    check("Opt-in OB OFF accumulates time despite high charge",
          ngc_group_init(&group, &c.policy) &&
          ngc_nut_parse_with_policy("OB OFF", "100", "0", true, &s) &&
          ngc_group_step(&group, 0, s.sample) == NGC_STEP_UNCHANGED);
    all = true;
    for (uint64_t t = 5000; t < 300000; t += 5000)
        all = all && ngc_group_step(&group, t, s.sample) == NGC_STEP_UNCHANGED;
    check("Opt-in time rule raises group at 300 seconds", all &&
          ngc_group_step(&group, 300000, s.sample) == NGC_STEP_RAISED && group.current == 2);
    check("Opt-in online OFF starts recovery without immediate reset",
          ngc_nut_parse_with_policy("OL OFF", "100", "2", true, &s) &&
          ngc_group_step(&group, 305000, s.sample) == NGC_STEP_UNCHANGED);
    all = true;
    for (uint64_t t = 310000; t < 605000; t += 5000)
        all = all && ngc_group_step(&group, t, s.sample) == NGC_STEP_UNCHANGED;
    check("Opt-in reset still requires full 300 seconds", all &&
          ngc_group_step(&group, 605000, s.sample) == NGC_STEP_RESET && group.current == 0);
    printf("\nNUT reader summary: %u passed, %u failed\n", passed, failed);
    return failed ? 1 : 0;
}
