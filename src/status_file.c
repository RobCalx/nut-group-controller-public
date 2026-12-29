/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "status_file.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

static bool directory_ok(int fd, uid_t owner, gid_t group)
{
    struct stat s;
    return fstat(fd, &s) == 0 && S_ISDIR(s.st_mode) &&
           s.st_uid == owner && s.st_gid == group && (s.st_mode & 07777) == 0700;
}

static bool file_ok(const struct stat *s, uid_t owner, gid_t group)
{
    return S_ISREG(s->st_mode) && s->st_uid == owner && s->st_gid == group &&
           (s->st_mode & 07777) == 0600 && s->st_nlink == 1 &&
           (s->st_size == (off_t)NGC_STATUS_RECORD_SIZE ||
            s->st_size == (off_t)NGC_STATUS_RECORD_TLS_SIZE);
}

static bool replaceable(int dir, uid_t owner, gid_t group)
{
    struct stat s;
    if (fstatat(dir, NGC_STATUS_FILE, &s, AT_SYMLINK_NOFOLLOW) != 0)
        return errno == ENOENT;
    /* A damaged old snapshot may be replaced by a valid one, provided
     * its type, ownership, permissions and link count are still safe. */
    return S_ISREG(s.st_mode) && s.st_uid == owner && s.st_gid == group &&
           (s.st_mode & 07777) == 0600 && s.st_nlink == 1;
}

bool ngc_status_file_publish(int dir, const struct ngc_config *cfg,
                             const struct ngc_status_record *record)
{
    uid_t owner = geteuid();
    gid_t group = getegid();
    unsigned char b[NGC_STATUS_RECORD_MAX_SIZE];
    const size_t size = ngc_status_record_size(cfg);
    if (!directory_ok(dir, owner, group) ||
        !ngc_status_record_encode(cfg, record, b, size) ||
        !replaceable(dir, owner, group))
        return false;
    int fd = openat(dir, NGC_STATUS_TEMP, O_WRONLY | O_CREAT | O_EXCL |
                    O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    bool ok = fchmod(fd, 0600) == 0;
    size_t off = 0;
    while (ok && off < size) {
        ssize_t n = write(fd, b + off, size - off);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { ok = false; break; }
        off += (size_t)n;
    }
    struct stat s;
    ok = ok && fstat(fd, &s) == 0 && file_ok(&s, owner, group) && s.st_size == (off_t)size;
    if (close(fd) != 0) ok = false;
    if (ok && replaceable(dir, owner, group) &&
        renameat(dir, NGC_STATUS_TEMP, dir, NGC_STATUS_FILE) == 0)
        return true;
    (void)unlinkat(dir, NGC_STATUS_TEMP, 0);
    return false;
}

enum ngc_status_file_result ngc_status_file_read(
    int dir, uid_t owner, gid_t group, const struct ngc_config *cfg,
    uint64_t now_ms, struct ngc_status_record *out)
{
    if (!out || !directory_ok(dir, owner, group))
        return NGC_STATUS_FILE_INVALID;
    int ref = openat(dir, NGC_STATUS_FILE, O_PATH | O_NOFOLLOW | O_CLOEXEC);
    if (ref < 0)
        return errno == ENOENT ? NGC_STATUS_FILE_UNAVAILABLE : NGC_STATUS_FILE_INVALID;
    struct stat before, after;
    if (fstat(ref, &before) != 0 || !file_ok(&before, owner, group)) {
        close(ref);
        return NGC_STATUS_FILE_INVALID;
    }
    char proc[64];
    int written = snprintf(proc, sizeof proc, "/proc/self/fd/%d", ref);
    int fd = written > 0 && (size_t)written < sizeof proc ?
             open(proc, O_RDONLY | O_CLOEXEC | O_NONBLOCK) : -1;
    close(ref);
    if (fd < 0) return NGC_STATUS_FILE_INVALID;
    unsigned char b[NGC_STATUS_RECORD_MAX_SIZE + 1u];
    size_t off = 0;
    bool ok = true;
    while (off < sizeof b) {
        ssize_t n = read(fd, b + off, sizeof b - off);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) { ok = false; break; }
        if (n == 0) break;
        off += (size_t)n;
    }
    /* A concurrent atomic replacement may unlink our old inode; the
     * already opened data must still be complete and otherwise unchanged. */
    ok = ok && off == (size_t)before.st_size && fstat(fd, &after) == 0 &&
         before.st_dev == after.st_dev && before.st_ino == after.st_ino &&
         before.st_uid == after.st_uid && before.st_gid == after.st_gid &&
         before.st_mode == after.st_mode && before.st_size == after.st_size &&
         after.st_nlink <= 1 &&
         before.st_mtim.tv_sec == after.st_mtim.tv_sec &&
         before.st_mtim.tv_nsec == after.st_mtim.tv_nsec;
    if (close(fd) != 0) ok = false;
    if (!ok) return NGC_STATUS_FILE_INVALID;
    switch (ngc_status_record_decode(cfg, b, off, now_ms, out)) {
    case NGC_STATUS_RECORD_OK: return NGC_STATUS_FILE_OK;
    case NGC_STATUS_RECORD_MISMATCH: return NGC_STATUS_FILE_MISMATCH;
    case NGC_STATUS_RECORD_STALE: return NGC_STATUS_FILE_STALE;
    case NGC_STATUS_RECORD_INVALID: return NGC_STATUS_FILE_INVALID;
    }
    return NGC_STATUS_FILE_INVALID;
}
