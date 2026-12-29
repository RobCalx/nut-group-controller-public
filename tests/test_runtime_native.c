/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "runtime.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static void pause_ms(void)
{
    struct timespec t = { .tv_nsec = 5000000 };
    (void)nanosleep(&t, NULL);
}
int main(int argc, char **argv)
{
    if (argc != 4) return 2;
    char *end;
    unsigned long port = strtoul(argv[1], &end, 10);
    if (*end || port == 0 || port > 65535) return 2;
    char cfg[512];
    int n = snprintf(cfg, sizeof cfg,
        "MODE=TEST\nNUT_SERVER=127.0.0.1\nNUT_PORT=%lu\n"
        "PHYSICAL_UPS=zinto\nCONTROL_UPS=control\nINTERVAL=1\n"
        "CONNECT_TIMEOUT=1\nQUERY_TIMEOUT=2\n"
        "GROUP 1 60 90\nGROUP 2 300 75\nGROUP 3 600 50\n", port);
    struct ngc_config c;
    if (n <= 0 || (size_t)n >= sizeof cfg ||
        !ngc_config_parse(cfg, (size_t)n, &c, NULL)) return 2;
    int state = open(argv[2], O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    int pub = open(argv[3], O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    struct ngc_runtime r = NGC_RUNTIME_INITIALIZER;
    struct ngc_runtime_report p;
    if (state < 0 || pub < 0 || !ngc_runtime_open(&r, &c, state, pub, getegid(), true))
        return 2;
    unsigned publications = 0, stale = 0;
    bool confirmed = false, fault = false;
    for (unsigned i = 0; i < 3000 && !confirmed; ++i) {
        enum ngc_runtime_result result = ngc_runtime_step(&r, &p);
        if (result == NGC_RUNTIME_FAILED) { fault = true; break; }
        if (result == NGC_RUNTIME_OBSERVED) {
            printf("Observation: NUT=%d controller=%d advertised=%u file=%u\n",
                   (int)p.nut, (int)p.controller, p.snapshot.published_group,
                   r.controller.publisher.current);
            if (p.nut != NGC_NUT_OK) { fault = true; break; }
            if (p.controller == NGC_CTRL_PUBLISHED) ++publications;
            if (p.controller == NGC_CTRL_WAIT_READBACK) ++stale;
            confirmed = p.controller == NGC_CTRL_CONFIRMED &&
                        r.controller.confirmed_group == 3;
        }
        if (!confirmed) pause_ms();
    }
    ngc_runtime_stop(&r);
    bool stopped = false;
    for (unsigned i = 0; i < 1000; ++i) {
        if (ngc_runtime_step(&r, &p) == NGC_RUNTIME_STOPPED) {
            stopped = ngc_runtime_close(&r);
            break;
        }
        pause_ms();
    }
    struct ngc_store store = NGC_STORE_INITIALIZER;
    struct ngc_group saved;
    bool durable = stopped && ngc_store_open(&store, state, &c) &&
                   ngc_store_load(&store, &saved) == NGC_STORE_OK &&
                   saved.current == 3 && saved.active;
    ngc_store_close(&store);
    (void)close(state); (void)close(pub);
    printf("publications=%u stale=%u confirmed=%d stopped=%d durable=%d\n",
           publications, stale, confirmed, stopped, durable);
    return !fault && publications == 2 && stale == 1 && confirmed && stopped && durable ? 0 : 1;
}
