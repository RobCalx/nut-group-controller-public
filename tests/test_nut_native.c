/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "nut.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void pause_ms(void)
{
    struct timespec t = { .tv_nsec = 1000000 };
    (void)nanosleep(&t, NULL);
}

/* Only accepts a port, never a remote host. The test target is fixed to
 * loopback and has no publishing or shutdown code. */
int main(int argc, char **argv)
{
    const bool voltage = argc == 3 && !strcmp(argv[2], "--voltage");
    const bool ignore_off = argc == 3 && !strcmp(argv[2], "--ignore-off");
    if (argc != 2 && !voltage && !ignore_off) return 2;
    char *end;
    unsigned long port = strtoul(argv[1], &end, 10);
    if (*end || port == 0 || port > 65535) return 2;
    char text[512];
    int n = snprintf(text, sizeof text,
        "MODE=TEST\nNUT_SERVER=127.0.0.1\nNUT_PORT=%lu\n"
        "PHYSICAL_UPS=zinto\nCONTROL_UPS=control\nCONNECT_TIMEOUT=1\n"
        "QUERY_TIMEOUT=2\nIGNORE_OFF_STATUS=%s\nGROUP 2 300 75\n", port, ignore_off ? "YES" : "NO");
    struct ngc_config c = {0};
    if (n <= 0 || (size_t)n >= sizeof text ||
        !ngc_config_parse(text, (size_t)n, &c, NULL)) return 2;
    struct ngc_nut_reader r = NGC_NUT_READER_INITIALIZER;
    struct ngc_nut_snapshot s = {0};
    struct ngc_nut_voltage v = {0};
    if (!(voltage ? ngc_nut_voltage_start(&r, &c) : ngc_nut_start(&r, &c))) return 2;
    enum ngc_nut_result result = NGC_NUT_PENDING;
    for (unsigned i = 0; i < 5000 && result == NGC_NUT_PENDING; ++i) {
        result = voltage ? ngc_nut_voltage_poll(&r, &v) : ngc_nut_poll(&r, &s);
        if (result == NGC_NUT_PENDING) pause_ms();
    }
    if (result == NGC_NUT_PENDING) ngc_nut_cancel(&r);
    int reaped = 0;
    for (unsigned i = 0; i < 3000 && reaped == 0; ++i) {
        reaped = ngc_nut_reap(&r);
        if (reaped == 0) pause_ms();
    }
    if (voltage)
        printf("result=%d security=%d reaped=%d voltage=%s\n",
               (int)result, (int)v.security, reaped, v.value);
    else printf("result=%d power=%d valid=%d charge=%u group=%u reaped=%d raw=%s\n",
           (int)result, (int)s.sample.power, s.sample.charge_valid ? 1 : 0,
           s.sample.charge_centi, s.published_group, reaped, s.raw_status);
    return result == NGC_NUT_PENDING || reaped != 1 ? 1 : 0;
}
