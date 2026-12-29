/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "publish.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static unsigned passed, failed, writes;
static enum { NONE, FULL, SHORT, FILE_SYNC, DIR_SYNC, RENAME, TIME } fault;
ssize_t __real_write(int, const void *, size_t);
int __real_fsync(int);
int __real_renameat(int, const char *, int, const char *);
int __real_futimens(int, const struct timespec [2]);
ssize_t __wrap_write(int fd, const void *buf, size_t size)
{
    if (fault == FULL) { errno = ENOSPC; return -1; }
    if (fault == SHORT) {
        if (writes++ == 0) { errno = EINTR; return -1; }
        if (size > 7) size = 7;
    }
    return __real_write(fd, buf, size);
}
int __wrap_fsync(int fd)
{
    struct stat st;
    if (fstat(fd, &st) == 0 &&
        ((fault == DIR_SYNC && S_ISDIR(st.st_mode)) ||
         (fault == FILE_SYNC && S_ISREG(st.st_mode)))) {
        errno = EIO; return -1;
    }
    return __real_fsync(fd);
}
int __wrap_renameat(int a, const char *b, int c, const char *d)
{
    if (fault == RENAME) { errno = EIO; return -1; }
    return __real_renameat(a, b, c, d);
}
int __wrap_futimens(int fd, const struct timespec times[2])
{
    if (fault == TIME) { errno = EIO; return -1; }
    return __real_futimens(fd, times);
}

static void check(const char *label, bool ok)
{
    printf("%s: %s\n", label, ok ? "PASS" : "FAIL");
    if (ok) ++passed; else ++failed;
}
static void require(bool ok)
{
    if (!ok) { perror("Fixture setup"); exit(2); }
}
static void put(int dir, const char *name, const char *data, mode_t mode)
{
    int fd = openat(dir, name, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    require(fd >= 0);
    require(fchmod(fd, mode) == 0);
    require(write(fd, data, strlen(data)) == (ssize_t)strlen(data));
    require(close(fd) == 0);
}
static bool reopen(struct ngc_publisher *p, int dir, unsigned expected)
{
    ngc_publish_close(p);
    unsigned group = 999;
    return ngc_publish_open(p, dir, getegid(), NGC_MODE_TEST, &group) &&
           group == expected;
}
static bool rejected(int dir)
{
    struct ngc_publisher p = NGC_PUBLISH_INITIALIZER;
    unsigned current = 999;
    bool ok = !ngc_publish_open(&p, dir, getegid(), NGC_MODE_TEST, &current) &&
              current == 999;
    ngc_publish_close(&p);
    return ok;
}
int main(void)
{
    char zero[256], two[256], five[256], max[256], data[256];
    require(ngc_publish_format(0, zero, sizeof zero) &&
            ngc_publish_format(2, two, sizeof two) &&
            ngc_publish_format(5, five, sizeof five) &&
            ngc_publish_format(255, max, sizeof max));
    check("Canonical control definition matches intended NUT fields",
        !strcmp(zero, "device.mfr: Local\ndevice.model: Shutdown Group Controller\n"
                     "ups.status: OL\nshutdown.group: 0\n"));
    check("Group 255 supported; out-of-range refused",
          strstr(max, "shutdown.group: 255\n") != NULL &&
          !ngc_publish_format(256, data, sizeof data));
    check("Short or null buffer rejected", !ngc_publish_format(0, data, 2) &&
          !ngc_publish_format(0, NULL, 0));

    char path[] = "build/ngc-publish.XXXXXX";
    require(mkdtemp(path) != NULL);
    int dir = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    require(dir >= 0);
    require(fchmod(dir, 02750) == 0);
    struct ngc_publisher p = NGC_PUBLISH_INITIALIZER, other = NGC_PUBLISH_INITIALIZER;
    unsigned group = 999;
    struct stat before, after;
    check("Missing target refused, never initialised by publisher", rejected(dir) &&
          fstatat(dir, NGC_PUBLISH_FILE, &before, 0) != 0 && errno == ENOENT);
    put(dir, NGC_PUBLISH_FILE, zero, 0640);
    put(dir, "control.dev", "untouched production sentinel\n", 0640);
    check("LIVE refuses shared TEST publication directory",
          !ngc_publish_open(&p, dir, getegid(), NGC_MODE_LIVE, &group));
    require(fchmod(dir, 02770) == 0);
    check("Group-writable directory refused", rejected(dir));
    require(fchmod(dir, 02750) == 0);
    check("Trusted TEST directory opens with existing group",
          ngc_publish_open(&p, dir, getegid(), NGC_MODE_TEST, &group) && group == 0);
    require(p.directory >= 0);
    check("Second publisher excluded",
          !ngc_publish_open(&other, dir, getegid(), NGC_MODE_TEST, &group));
    fflush(stdout);
    pid_t pid = fork();
    require(pid >= 0);
    if (pid == 0) {
        ngc_publish_close(&p);
        _exit(ngc_publish_open(&other, dir, getegid(), NGC_MODE_TEST, &group) ? 1 : 0);
    }
    int status;
    require(waitpid(pid, &status, 0) == pid);
    check("Independent process excluded", WIFEXITED(status) && WEXITSTATUS(status) == 0);
    require(fstatat(dir, NGC_PUBLISH_FILE, &before, 0) == 0);
    check("Unchanged group does not replace or touch file",
          ngc_publish_set(&p, 0, 0) == NGC_PUBLISH_UNCHANGED &&
          fstatat(dir, NGC_PUBLISH_FILE, &after, 0) == 0 &&
          before.st_ino == after.st_ino && before.st_mtim.tv_sec == after.st_mtim.tv_sec &&
          before.st_mtim.tv_nsec == after.st_mtim.tv_nsec);
    int old = openat(dir, NGC_PUBLISH_FILE, O_RDONLY | O_CLOEXEC);
    require(old >= 0);
    check("Group two atomically published", ngc_publish_set(&p, 0, 2) == NGC_PUBLISH_WRITTEN);
    require(fstatat(dir, NGC_PUBLISH_FILE, &after, 0) == 0);
    ssize_t n = read(old, data, sizeof data);
    require(close(old) == 0);
    check("Old reader sees only complete old data", before.st_ino != after.st_ino &&
          n == (ssize_t)strlen(zero) && !memcmp(data, zero, (size_t)n));
    check("Replacement has correct mode, owner and group",
          (after.st_mode & 07777u) == 0640 && after.st_uid == geteuid() &&
          after.st_gid == getegid() && after.st_nlink == 1);
    check("Whole-second mtime increases on replacement", after.st_mtime > before.st_mtime);
    before = after;
    check("Skipped group update visible in new inode",
          ngc_publish_set(&p, 2, 5) == NGC_PUBLISH_WRITTEN && reopen(&p, dir, 5) &&
          fstatat(dir, NGC_PUBLISH_FILE, &after, 0) == 0 &&
          after.st_mtime > before.st_mtime && before.st_ino != after.st_ino);
    check("Nonzero decrease refused and prior group preserved",
          ngc_publish_set(&p, 5, 2) == NGC_PUBLISH_ERROR && p.failed && reopen(&p, dir, 5));
    check("Mismatched expected group poisons publisher",
          ngc_publish_set(&p, 2, 6) == NGC_PUBLISH_ERROR && p.failed && reopen(&p, dir, 5));
    check("Explicit zero reset supported", ngc_publish_set(&p, 5, 0) == NGC_PUBLISH_WRITTEN &&
          reopen(&p, dir, 0));
    check("Maximum group update works", ngc_publish_set(&p, 0, 255) == NGC_PUBLISH_WRITTEN &&
          reopen(&p, dir, 255));
    require(ngc_publish_set(&p, 255, 0) == NGC_PUBLISH_WRITTEN);
    fault = FULL;
    bool ok = ngc_publish_set(&p, 0, 2) == NGC_PUBLISH_ERROR;
    fault = NONE;
    check("Disk-full error keeps preceding group", ok && p.failed && reopen(&p, dir, 0));
    fault = SHORT; writes = 0;
    ok = ngc_publish_set(&p, 0, 2) == NGC_PUBLISH_WRITTEN;
    fault = NONE;
    check("Interrupted and short writes complete", ok && writes > 2 && reopen(&p, dir, 2));
    fault = FILE_SYNC;
    ok = ngc_publish_set(&p, 2, 5) == NGC_PUBLISH_ERROR;
    fault = NONE;
    check("File fsync failure keeps preceding group", ok && p.failed && reopen(&p, dir, 2));
    fault = RENAME;
    ok = ngc_publish_set(&p, 2, 5) == NGC_PUBLISH_ERROR;
    fault = NONE;
    check("Rename failure keeps preceding group", ok && p.failed && reopen(&p, dir, 2));
    /* Guarantee the old mtime is in the future to force futimens. */
    ngc_publish_close(&p);
    require(fstatat(dir, NGC_PUBLISH_FILE, &before, 0) == 0);
    struct timespec times[2] = {{ .tv_nsec = UTIME_OMIT },
                                { .tv_sec = before.st_mtime + 3600 }};
    require(utimensat(dir, NGC_PUBLISH_FILE, times, 0) == 0);
    require(reopen(&p, dir, 2));
    fault = TIME;
    ok = ngc_publish_set(&p, 2, 5) == NGC_PUBLISH_ERROR;
    fault = NONE;
    check("Timestamp failure never publishes", ok && p.failed && reopen(&p, dir, 2));
    fault = DIR_SYNC;
    ok = ngc_publish_set(&p, 2, 5) == NGC_PUBLISH_ERROR;
    fault = NONE;
    check("Directory fsync failure visible even after rename",
          ok && p.failed && ngc_publish_set(&p, 5, 0) == NGC_PUBLISH_ERROR &&
          reopen(&p, dir, 5));

    put(dir, NGC_PUBLISH_TEMP, "abandoned", 0640);
    check("Safe abandoned temporary file replaced", ngc_publish_set(&p, 5, 0) == NGC_PUBLISH_WRITTEN);
    require(symlinkat(NGC_PUBLISH_FILE, dir, NGC_PUBLISH_TEMP) == 0);
    check("Unsafe temporary symlink rejected", ngc_publish_set(&p, 0, 2) == NGC_PUBLISH_ERROR &&
          p.failed);
    require(unlinkat(dir, NGC_PUBLISH_TEMP, 0) == 0);
    require(reopen(&p, dir, 0));
    require(renameat(dir, NGC_PUBLISH_LOCK, dir, "old-lock") == 0);
    put(dir, NGC_PUBLISH_LOCK, "", 0600);
    check("Lock replacement recognised", ngc_publish_set(&p, 0, 2) == NGC_PUBLISH_ERROR && p.failed);
    ngc_publish_close(&p);
    require(unlinkat(dir, "old-lock", 0) == 0);
    require(reopen(&p, dir, 0));
    require(unlinkat(dir, NGC_PUBLISH_FILE, 0) == 0);
    put(dir, NGC_PUBLISH_FILE, zero, 0640);
    check("Unexpected target replacement recognised even if same group",
          ngc_publish_set(&p, 0, 2) == NGC_PUBLISH_ERROR && p.failed);
    ngc_publish_close(&p);
    require(fchmodat(dir, NGC_PUBLISH_FILE, 0660, 0) == 0);
    check("Writable group target refused", rejected(dir));
    require(fchmodat(dir, NGC_PUBLISH_FILE, 0640, 0) == 0);
    require(linkat(dir, NGC_PUBLISH_FILE, dir, "hardlink", 0) == 0);
    check("Hard-linked target refused", rejected(dir));
    require(unlinkat(dir, "hardlink", 0) == 0);
    require(unlinkat(dir, NGC_PUBLISH_FILE, 0) == 0);
    require(symlinkat("control.dev", dir, NGC_PUBLISH_FILE) == 0);
    check("Symlink target refused", rejected(dir));
    require(unlinkat(dir, NGC_PUBLISH_FILE, 0) == 0);
    require(mkfifoat(dir, NGC_PUBLISH_FILE, 0640) == 0);
    check("FIFO target refused without data open", rejected(dir));
    require(unlinkat(dir, NGC_PUBLISH_FILE, 0) == 0);
    put(dir, NGC_PUBLISH_FILE, "shutdown.group: 0\n", 0640);
    check("Incomplete definition refused", rejected(dir));
    require(unlinkat(dir, NGC_PUBLISH_FILE, 0) == 0);
    require(snprintf(data, sizeof data, "%sshutdown.group: 3\n", zero) > 0);
    put(dir, NGC_PUBLISH_FILE, data, 0640);
    check("Duplicate variable refused", rejected(dir));
    require(unlinkat(dir, NGC_PUBLISH_FILE, 0) == 0);
    put(dir, NGC_PUBLISH_FILE, five, 0640);
    require(reopen(&p, dir, 5));
    ngc_publish_close(&p);
    int sentinel = openat(dir, "control.dev", O_RDONLY | O_CLOEXEC);
    require(sentinel >= 0);
    n = read(sentinel, data, sizeof data);
    close(sentinel);
    check("Production sentinel never touched", n == (ssize_t)strlen("untouched production sentinel\n") &&
          !memcmp(data, "untouched production sentinel\n", (size_t)n));
    require(unlinkat(dir, NGC_PUBLISH_FILE, 0) == 0);
    require(unlinkat(dir, NGC_PUBLISH_LOCK, 0) == 0);
    require(unlinkat(dir, "control.dev", 0) == 0);
    check("LIVE never creates a missing control definition",
          !ngc_publish_open(&p, dir, getegid(), NGC_MODE_LIVE, &group) &&
          fstatat(dir, NGC_PUBLISH_LIVE_FILE, &before, 0) != 0 && errno == ENOENT);
    put(dir, NGC_PUBLISH_LIVE_FILE, zero, 0640);
    check("TEST cannot open the LIVE-only definition", rejected(dir));
    check("Explicit LIVE opens canonical control.dev",
          ngc_publish_open(&p, dir, getegid(), NGC_MODE_LIVE, &group) && group == 0);
    check("Second LIVE publisher excluded",
          !ngc_publish_open(&other, dir, getegid(), NGC_MODE_LIVE, &group));
    check("LIVE publishes with production basename and no TEST file",
          ngc_publish_set(&p, 0, 2) == NGC_PUBLISH_WRITTEN &&
          fstatat(dir, NGC_PUBLISH_FILE, &before, 0) != 0 && errno == ENOENT);
    check("LIVE rejects a nonzero decrease",
          ngc_publish_set(&p, 2, 1) == NGC_PUBLISH_ERROR);
    ngc_publish_close(&p);
    check("LIVE reopens latched group and allows explicit reset",
          ngc_publish_open(&p, dir, getegid(), NGC_MODE_LIVE, &group) && group == 2 &&
          ngc_publish_set(&p, 2, 0) == NGC_PUBLISH_WRITTEN);
    put(dir, NGC_PUBLISH_FILE, zero, 0640);
    check("Unexpected TEST definition blocks ongoing LIVE publication",
          ngc_publish_set(&p, 0, 2) == NGC_PUBLISH_ERROR);
    ngc_publish_close(&p);
    require(unlinkat(dir, NGC_PUBLISH_FILE, 0) == 0);
    require(unlinkat(dir, NGC_PUBLISH_LOCK, 0) == 0);
    require(unlinkat(dir, NGC_PUBLISH_LIVE_FILE, 0) == 0);
    require(unlinkat(dir, NGC_PUBLISH_LIVE_LOCK, 0) == 0);
    require(close(dir) == 0);
    check("Temporary fixture removed", rmdir(path) == 0);
    printf("\nPublisher summary: %u passed, %u failed\n", passed, failed);
    return failed ? 1 : 0;
}
