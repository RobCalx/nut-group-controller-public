/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Test-only NUT implementation; no sockets or real NUT access. */
#define _POSIX_C_SOURCE 200809L
#include <upsclient.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
static int stalled;
int upscli_init(int verify, const char *path, const char *name, const char *pass)
{
    static const char noise[] = "FAKE LIBRARY CHATTER\n";
    (void)write(STDOUT_FILENO, noise, sizeof noise - 1u);
    (void)write(STDERR_FILENO, noise, sizeof noise - 1u);
    return !verify && !path && !name && !pass;
}
int upscli_cleanup(void) { return 1; }
int upscli_tryconnect(UPSCONN_t *c, const char *host, uint16_t port, int flags,
                      struct timeval *limit)
{
    (void)c; (void)port; (void)flags; (void)limit;
    stalled = !strcmp(host, "stall.test");
    return 0;
}
int upscli_ssl(UPSCONN_t *c) { (void)c; return 0; }
int upscli_upserror(UPSCONN_t *c) { return c->error; }
int upscli_disconnect(UPSCONN_t *c) { return (c->step == 3 || c->step == 100) ? 0 : -1; }
int upscli_get(UPSCONN_t *c, size_t n, const char **q, size_t *count, char ***answer)
{
    static char *a[4];
    static char *dev[] = {"zinto", "zinto", "control"};
    static char *var[] = {"ups.status", "battery.charge", "shutdown.group"};
    static char *val[] = {"OL", "100", "0"};
    if (n == 3 && !strcmp(q[2], "battery.voltage") &&
        !strcmp(q[0], "VAR") && !strcmp(q[1], "zinto") && c->step == 0) {
        c->step = 100;
        a[0] = "VAR"; a[1] = "zinto"; a[2] = "battery.voltage"; a[3] = "27.30";
        *count = 4; *answer = a;
        return 0;
    }
    if (c->step == 0) {
        const char *path = getenv("NGC_TEST_QUERY_MARKER");
        if (path) {
            FILE *f = fopen(path, "w");
            if (f) { fprintf(f, "%ld\n", (long)getpid()); fclose(f); }
        }
    }
    if (stalled) for (;;) pause();
    int i = c->step++;
    if (i < 0 || i > 2 || n != 3 || strcmp(q[0], "VAR") ||
        strcmp(q[1], dev[i]) || strcmp(q[2], var[i])) return -1;
    a[0] = "VAR"; a[1] = dev[i]; a[2] = var[i]; a[3] = val[i];
    *count = 4; *answer = a;
    return 0;
}
