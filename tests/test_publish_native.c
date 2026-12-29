/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "publish.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

/* Test-only helper, never writes the production control.dev name. */
static bool group_arg(const char *text, unsigned *out)
{
    char *end;
    unsigned long n = strtoul(text, &end, 10);
    if (end == text || *end != '\0' || n > NGC_MAX_GROUP) return false;
    *out = (unsigned)n;
    return true;
}
int main(int argc, char **argv)
{
    unsigned expected, next, current;
    if (argc != 4 || geteuid() == 0 || !group_arg(argv[2], &expected) ||
        !group_arg(argv[3], &next)) return 2;
    int dir = open(argv[1], O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (dir < 0) return 2;
    struct ngc_publisher p = NGC_PUBLISH_INITIALIZER;
    bool ok = ngc_publish_open(&p, dir, getegid(), NGC_MODE_TEST, &current) &&
              current == expected &&
              ngc_publish_set(&p, expected, next) == NGC_PUBLISH_WRITTEN;
    ngc_publish_close(&p);
    close(dir);
    if (!ok) fprintf(stderr, "TEST fixture update failed\n");
    return ok ? 0 : 1;
}
