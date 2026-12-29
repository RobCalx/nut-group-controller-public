/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Test-only probes of the native adapter and deadline-bounded worker. */
#define _POSIX_C_SOURCE 200809L
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/time.h>
#include "nut_transport.h"
#include "nut.h"
#include <time.h>

enum { REJECTED = 3, FAILED = 4 };

static bool get(UPSCONN_t *conn, const char *device, const char *var,
                const char *expected)
{
    const char *q[] = {"VAR", device, var};
    size_t n = 0;
    char **a = NULL;
    return upscli_get(conn, 3, q, &n, &a) == 0 && n == 4 && a &&
           a[0] && a[1] && a[2] && a[3] &&
           !strcmp(a[0], q[0]) && !strcmp(a[1], device) &&
           !strcmp(a[2], var) && !strcmp(a[3], expected);
}

static void pause_ms(void)
{
    struct timespec t = { .tv_nsec = 1000000 };
    (void)nanosleep(&t, NULL);
}

static int worker(int argc, char **argv)
{
    if (argc != 6) return 2;
    const bool plain = !strcmp(argv[1], "worker-plain");
    const bool live = !strcmp(argv[1], "worker-live");
    const bool voltage = !strcmp(argv[1], "worker-voltage");
    char text[1024], trust[NGC_CERTPATH_MAX + 32u] = {0};
    if (!plain) {
        int n = snprintf(trust, sizeof trust, "CERTPATH=%s\n", argv[3]);
        if (n <= 0 || (size_t)n >= sizeof trust) return 2;
    }
    int n = snprintf(text, sizeof text,
        "MODE=%s\nNUT_SERVER=localhost\nNUT_PORT=%s\n"
        "NUT_TRANSPORT=%s\n%sPHYSICAL_UPS=%s\nCONTROL_UPS=%s\n"
        "CONNECT_TIMEOUT=2\nQUERY_TIMEOUT=5\nGROUP 3 300 75\n",
        live ? "LIVE" : "TEST", argv[2], plain ? "PLAIN" : "TLS_REQUIRED",
        trust, argv[4], argv[5]);
    struct ngc_config c;
    if (n <= 0 || (size_t)n >= sizeof text || !ngc_config_parse(text, (size_t)n, &c, NULL))
        return 2;
    struct ngc_nut_reader r = NGC_NUT_READER_INITIALIZER;
    struct ngc_nut_snapshot s = {0};
    struct ngc_nut_voltage v = {0};
    if (!(voltage ? ngc_nut_voltage_start(&r, &c) : ngc_nut_start(&r, &c))) return FAILED;
    enum ngc_nut_result result = NGC_NUT_PENDING;
    for (unsigned i = 0; i < 7000 && result == NGC_NUT_PENDING; ++i) {
        result = voltage ? ngc_nut_voltage_poll(&r, &v) : ngc_nut_poll(&r, &s);
        if (result == NGC_NUT_PENDING) pause_ms();
    }
    if (result == NGC_NUT_PENDING) ngc_nut_cancel(&r);
    int reaped = 0;
    for (unsigned i = 0; i < 2000 && reaped == 0; ++i) {
        reaped = ngc_nut_reap(&r);
        if (!reaped) pause_ms();
    }
    if (reaped != 1) return FAILED;
    if (voltage) {
        if (result == NGC_NUT_OK && v.security == NGC_NUT_SECURITY_TLS_VERIFIED &&
            !strcmp(v.value, "27.30")) {
            puts("Worker observed verified physical voltage 27.30");
            return 0;
        }
        if ((result == NGC_NUT_ERROR || result == NGC_NUT_TIMEOUT) &&
            v.security == NGC_NUT_SECURITY_UNKNOWN && !v.value[0]) {
            puts("Worker refused voltage and reaped child");
            return REJECTED;
        }
        return FAILED;
    }
    if (result == NGC_NUT_OK && s.sample.power == NGC_POWER_ONLINE &&
        s.sample.charge_valid && s.sample.charge_centi == 10000 &&
        s.published_group == 3 && !strcmp(s.raw_status, "OL") &&
        s.security == (plain ? NGC_NUT_SECURITY_PLAIN : NGC_NUT_SECURITY_TLS_VERIFIED)) {
        puts("Worker observed physical mains/100% and distinct control group 3");
        return 0;
    }
    if ((result == NGC_NUT_ERROR || result == NGC_NUT_TIMEOUT) &&
        s.sample.power == NGC_POWER_UNKNOWN && !s.sample.charge_valid &&
        s.sample.charge_centi == 0 && s.published_group == 0 &&
        s.security == NGC_NUT_SECURITY_UNKNOWN && ngc_nut_raw_status_valid(s.raw_status, false)) {
        puts("Worker refused observation and reaped child");
        return REJECTED;
    }
    return FAILED;
}

int main(int argc, char **argv)
{
    if (argc >= 2 && (!strcmp(argv[1], "worker-test") ||
                      !strcmp(argv[1], "worker-live") ||
                      !strcmp(argv[1], "worker-plain") ||
                      !strcmp(argv[1], "worker-voltage")))
        return worker(argc, argv);
    if (argc == 2 && !strcmp(argv[1], "--backend")) {
        bool supported = ngc_nut_tls_supported();
        puts(supported ? "Reviewed NSS backend candidate" : "Unqualified TLS backend");
        return supported ? 0 : FAILED;
    }
    if (argc != 5 || (strcmp(argv[1], "strict") && strcmp(argv[1], "plain")))
        return 2;
    bool strict = !strcmp(argv[1], "strict");
    char *end = NULL;
    unsigned long port = strtoul(argv[2], &end, 10);
    if (!end || *end || !port || port > UINT16_MAX)
        return 2;
    UPSCONN_t conn = {0};
    struct timeval limit = {.tv_sec = 2};
    enum ngc_nut_connect_result result = ngc_nut_connect(
        &conn, "localhost", (uint16_t)port, &limit, strict, strict ? argv[3] : NULL);
    if (result == NGC_NUT_CONNECT_REJECTED) {
        puts("Connection rejected before GET");
        return REJECTED;
    }
    if (result != NGC_NUT_CONNECT_OK) {
        fputs("Native connection setup failed before GET\n", stderr);
        return FAILED;
    }
    int ssl = upscli_ssl(&conn);
    printf("upscli_ssl=%d\n", ssl);
    bool ok = ssl == (strict ? 1 : 0) &&
              get(&conn, argv[4], "ups.status", "OL") &&
              get(&conn, argv[4], "battery.charge", "100") &&
              get(&conn, argv[4], "shutdown.group", "2");
    if (!ngc_nut_disconnect(&conn)) ok = false;
    if (ok) puts("All three read-only queries matched");
    return ok ? 0 : FAILED;
}
