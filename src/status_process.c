/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "status_process.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static bool start_time(int dir, uint64_t *out)
{
    char text[4096];
    int fd = openat(dir, "stat", O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return false;
    size_t off = 0;
    bool ok = true;
    while (off < sizeof text - 1u) {
        ssize_t n = read(fd, text + off, sizeof text - 1u - off);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) { ok = false; break; }
        if (!n) break;
        off += (size_t)n;
    }
    if (close(fd) != 0) ok = false;
    if (!ok || off == 0 || off == sizeof text - 1u) return false;
    text[off] = '\0';
    /* comm, field 2, may contain spaces and closing parentheses. */
    const char *end = strrchr(text, ')');
    if (!end || strlen(end) < 5 || end[1] != ' ' || end[3] != ' ' ||
        end[2] == 'Z' || end[2] == 'X' || end[2] == 'x')
        return false;
    const char *p = end + 4; /* field 4; field 22 is the start time */
    for (unsigned field = 4; field < 22; ++field) {
        const char *space = strchr(p, ' ');
        if (!space || space == p) return false;
        p = space + 1;
    }
    if (*p < '0' || *p > '9') return false;
    errno = 0;
    char *finish;
    uintmax_t value = strtoumax(p, &finish, 10);
    if (errno || finish == p || *finish != ' ' || value > UINT64_MAX)
        return false;
    *out = (uint64_t)value;
    return true;
}

bool ngc_status_process(uint64_t pid, uid_t owner, gid_t group, uint64_t *out)
{
    if (!out || pid == 0 || pid > INT_MAX) return false;
    char path[64];
    int n = snprintf(path, sizeof path, "/proc/%" PRIu64, pid);
    if (n <= 0 || (size_t)n >= sizeof path) return false;
    int dir = open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dir < 0) return false;
    struct stat s, exe, self;
    uint64_t ticks;
    bool ok = fstat(dir, &s) == 0 && s.st_uid == owner && s.st_gid == group &&
              stat("/proc/self/exe", &self) == 0 &&
              fstatat(dir, "exe", &exe, 0) == 0 &&
              self.st_dev == exe.st_dev && self.st_ino == exe.st_ino &&
              start_time(dir, &ticks);
    close(dir);
    if (!ok) return false;
    *out = ticks;
    return true;
}
