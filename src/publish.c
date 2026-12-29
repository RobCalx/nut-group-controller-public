/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "publish.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <unistd.h>

#define CAP 256u
static const char prefix[] =
    "device.mfr: Local\n"
    "device.model: Shutdown Group Controller\n"
    "ups.status: OL\n"
    "shutdown.group: ";

bool ngc_publish_format(unsigned group, char *out, size_t capacity)
{
    if (group > NGC_MAX_GROUP || out == NULL)
        return false;
    char data[CAP];
    int n = snprintf(data, sizeof data, "%s%u\n", prefix, group);
    if (n < 0 || (size_t)n >= sizeof data || (size_t)n >= capacity)
        return false;
    memcpy(out, data, (size_t)n + 1);
    return true;
}

static bool parse(const char *data, size_t n, unsigned *group)
{
    size_t off = sizeof prefix - 1;
    if (n <= off || memcmp(data, prefix, off) != 0)
        return false;
    unsigned value = 0;
    for (size_t i = off; i < n && data[i] != '\n'; ++i) {
        if (data[i] < '0' || data[i] > '9' || value > 25)
            return false;
        value = value * 10u + (unsigned)(data[i] - '0');
    }
    char canonical[CAP];
    if (!ngc_publish_format(value, canonical, sizeof canonical) ||
        strlen(canonical) != n || memcmp(data, canonical, n) != 0)
        return false;
    *group = value;
    return true;
}

static bool directory_ok(int fd, gid_t gid)
{
    struct stat st;
    int flags = fcntl(fd, F_GETFL);
    return flags >= 0 && (flags & O_PATH) == 0 &&
           fstat(fd, &st) == 0 && S_ISDIR(st.st_mode) &&
           st.st_uid == geteuid() && st.st_gid == gid &&
           (st.st_mode & 07777u) == 02750u;
}

static bool file_ok(const struct stat *st, gid_t gid, mode_t mode)
{
    return S_ISREG(st->st_mode) && st->st_uid == geteuid() && st->st_gid == gid &&
           st->st_nlink == 1 && (st->st_mode & 07777u) == mode;
}

static bool same_inode(const struct stat *a, const struct stat *b)
{
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino;
}
static bool same_record(const struct stat *a, const struct stat *b)
{
    return same_inode(a, b) && a->st_size == b->st_size &&
           a->st_mtim.tv_sec == b->st_mtim.tv_sec &&
           a->st_mtim.tv_nsec == b->st_mtim.tv_nsec &&
           a->st_ctim.tv_sec == b->st_ctim.tv_sec &&
           a->st_ctim.tv_nsec == b->st_ctim.tv_nsec;
}

/* 0 absent, 1 safe, -1 unsafe or I/O error. */
static int leaf(const struct ngc_publisher *p, const char *name, mode_t mode,
                struct stat *st)
{
    if (fstatat(p->directory, name, st, AT_SYMLINK_NOFOLLOW) != 0)
        return errno == ENOENT ? 0 : -1;
    return file_ok(st, p->reader_gid, mode) ? 1 : -1;
}

static bool named(const struct ngc_publisher *p, const char *name, mode_t mode,
                  int fd)
{
    struct stat a, b;
    return fstat(fd, &a) == 0 && file_ok(&a, p->reader_gid, mode) &&
           leaf(p, name, mode, &b) == 1 && same_inode(&a, &b);
}

/* Pin only regular safe leaves before opening data. */
static int existing(const struct ngc_publisher *p, const char *name,
                    mode_t mode, int flags)
{
    int pin = openat(p->directory, name, O_PATH | O_NOFOLLOW | O_CLOEXEC);
    if (pin < 0)
        return -1;
    struct stat a, b;
    char path[64];
    int n = snprintf(path, sizeof path, "/proc/self/fd/%d", pin);
    int fd = -1;
    if (n > 0 && (size_t)n < sizeof path && fstat(pin, &a) == 0 &&
        file_ok(&a, p->reader_gid, mode)) {
        fd = open(path, flags | O_NONBLOCK | O_CLOEXEC);
        if (fd >= 0 && (fstat(fd, &b) != 0 || !same_record(&a, &b) ||
                        !named(p, name, mode, fd))) {
            close(fd); fd = -1;
        }
    }
    close(pin);
    return fd;
}

static int create(const struct ngc_publisher *p, const char *name, mode_t mode)
{
    int fd = openat(p->directory, name, O_RDWR | O_CREAT | O_EXCL |
                    O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd >= 0 && (fchmod(fd, mode) != 0 || !named(p, name, mode, fd))) {
        close(fd); errno = EINVAL; return -1;
    }
    return fd;
}

static const char *target(const struct ngc_publisher *p)
{ return p->mode == NGC_MODE_LIVE ? NGC_PUBLISH_LIVE_FILE : NGC_PUBLISH_FILE; }
static const char *lock_name(const struct ngc_publisher *p)
{ return p->mode == NGC_MODE_LIVE ? NGC_PUBLISH_LIVE_LOCK : NGC_PUBLISH_LOCK; }
static const char *temp_name(const struct ngc_publisher *p)
{ return p->mode == NGC_MODE_LIVE ? NGC_PUBLISH_LIVE_TEMP : NGC_PUBLISH_TEMP; }

/* LIVE must not share a TEST publication directory. Do not follow links
 * or read TEST data; even an unsafe or dangling TEST leaf refuses LIVE. */
static bool separate(const struct ngc_publisher *p)
{
    if (p->mode == NGC_MODE_TEST) return true;
    if (p->mode != NGC_MODE_LIVE) return false;
    struct stat st;
    return fstatat(p->directory, NGC_PUBLISH_FILE, &st, AT_SYMLINK_NOFOLLOW) != 0 &&
           errno == ENOENT;
}

static bool ready(const struct ngc_publisher *p)
{
    return p != NULL && !p->failed && p->directory >= 0 && p->lock >= 0 &&
           directory_ok(p->directory, p->reader_gid) && separate(p) &&
           named(p, lock_name(p), 0600, p->lock);
}

void ngc_publish_close(struct ngc_publisher *p)
{
    if (p == NULL) return;
    if (p->lock >= 0) close(p->lock);
    if (p->directory >= 0) close(p->directory);
    *p = (struct ngc_publisher)NGC_PUBLISH_INITIALIZER;
}

static bool read_record(struct ngc_publisher *p, unsigned *group, struct stat *st)
{
    char data[CAP];
    int fd = existing(p, target(p), 0640, O_RDONLY);
    if (fd < 0) return false;
    struct stat before, after, entry;
    size_t n = 0;
    bool ok = fstat(fd, &before) == 0 && before.st_size > 0 &&
              before.st_size < (off_t)sizeof data;
    if (ok) {
        while (n < sizeof data) {
            ssize_t got = read(fd, data + n, sizeof data - n);
            if (got < 0 && errno == EINTR) continue;
            if (got < 0) { ok = false; break; }
            if (got == 0) break;
            n += (size_t)got;
        }
    }
    ok = ok && n == (size_t)before.st_size && n < sizeof data &&
         fstat(fd, &after) == 0 && file_ok(&after, p->reader_gid, 0640) &&
         same_record(&before, &after) &&
         leaf(p, target(p), 0640, &entry) == 1 &&
         same_record(&after, &entry) && parse(data, n, group);
    if (close(fd) != 0 || !ok) return false;
    *st = after;
    return true;
}

bool ngc_publish_open(struct ngc_publisher *p, int directory, gid_t gid,
                      enum ngc_mode mode, unsigned *current)
{
    if (p == NULL || p->directory != -1 || p->lock != -1 || current == NULL ||
        (mode != NGC_MODE_TEST && mode != NGC_MODE_LIVE) || !directory_ok(directory, gid))
        return false;
    p->directory = fcntl(directory, F_DUPFD_CLOEXEC, 3);
    if (p->directory < 0) return false;
    p->reader_gid = gid;
    p->mode = mode;
    if (!separate(p)) { ngc_publish_close(p); return false; }
    p->lock = create(p, lock_name(p), 0600);
    if (p->lock < 0 && errno == EEXIST)
        p->lock = existing(p, lock_name(p), 0600, O_RDWR);
    if (p->lock < 0 || flock(p->lock, LOCK_EX | LOCK_NB) != 0 ||
        !ready(p) || !read_record(p, &p->current, &p->record) || !ready(p)) {
        ngc_publish_close(p);
        return false;
    }
    *current = p->current;
    return true;
}

static bool previous_ok(const struct ngc_publisher *p)
{
    struct stat st;
    return ready(p) && leaf(p, target(p), 0640, &st) == 1 &&
           same_record(&p->record, &st);
}

static bool write_all(int fd, const char *data, size_t n)
{
    size_t off = 0;
    while (off < n) {
        ssize_t got = write(fd, data + off, n - off);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) return false;
        off += (size_t)got;
    }
    return true;
}

/* dummy-once versions compare whole-second mtime. Ensure a strictly
 * increasing timestamp across replacements, even for rapid updates or
 * a backwards real-time clock step. This is not event timing. */
static bool new_timestamp(int fd, const struct stat *old)
{
    struct stat st;
    if (fstat(fd, &st) != 0) return false;
    if (st.st_mtime <= old->st_mtime) {
        time_t next;
        if (__builtin_add_overflow(old->st_mtime, (time_t)1, &next)) return false;
        struct timespec times[2] = {{ .tv_nsec = UTIME_OMIT }, { .tv_sec = next }};
        if (futimens(fd, times) != 0) return false;
    }
    return fstat(fd, &st) == 0 && st.st_mtime > old->st_mtime;
}

enum ngc_publish_result ngc_publish_set(struct ngc_publisher *p,
                                       unsigned expected, unsigned next)
{
    if (p == NULL || p->directory < 0 || p->failed) return NGC_PUBLISH_ERROR;
    if (!previous_ok(p) || expected != p->current || next > NGC_MAX_GROUP ||
        (next != 0 && next < expected)) {
        p->failed = true;
        return NGC_PUBLISH_ERROR;
    }
    if (next == expected) return NGC_PUBLISH_UNCHANGED;
    char data[CAP];
    int fd = -1;
    struct stat oldtmp, created, written, entry;
    bool owns = false, ok = false;
    int temp = leaf(p, temp_name(p), 0640, &oldtmp);
    if (temp < 0 || (temp == 1 && unlinkat(p->directory, temp_name(p), 0) != 0))
        goto done;
    fd = create(p, temp_name(p), 0640);
    if (fd < 0 || fstat(fd, &created) != 0) goto done;
    owns = true;
    if (!ngc_publish_format(next, data, sizeof data) ||
        !write_all(fd, data, strlen(data)) || !new_timestamp(fd, &p->record) ||
        fsync(fd) != 0 || !named(p, temp_name(p), 0640, fd) ||
        fstat(fd, &written) != 0 || written.st_size != (off_t)strlen(data))
        goto done;
    if (close(fd) != 0) { fd = -1; goto done; }
    fd = -1;
    if (!previous_ok(p) || leaf(p, temp_name(p), 0640, &entry) != 1 ||
        !same_record(&written, &entry) ||
        renameat(p->directory, temp_name(p), p->directory, target(p)) != 0)
        goto done;
    owns = false;
    if (fsync(p->directory) != 0 || !ready(p) ||
        leaf(p, target(p), 0640, &entry) != 1 ||
        !same_inode(&created, &entry) || entry.st_size != written.st_size ||
        entry.st_mtime != written.st_mtime)
        goto done;
    p->record = entry;
    p->current = next;
    ok = true;

done:
    if (fd >= 0) close(fd);
    if (owns && leaf(p, temp_name(p), 0640, &entry) == 1 &&
        same_inode(&created, &entry))
        (void)unlinkat(p->directory, temp_name(p), 0);
    if (!ok) p->failed = true;
    return ok ? NGC_PUBLISH_WRITTEN : NGC_PUBLISH_ERROR;
}
