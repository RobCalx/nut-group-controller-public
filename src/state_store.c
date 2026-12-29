/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "state_store.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <unistd.h>

static bool directory_ok(int fd)
{
    struct stat st;
    int flags = fcntl(fd, F_GETFL);
    return flags >= 0 && (flags & O_PATH) == 0 &&
           fstat(fd, &st) == 0 && S_ISDIR(st.st_mode) &&
           st.st_uid == geteuid() && st.st_gid == getegid() &&
           (st.st_mode & 07777u) == 0700u;
}

static bool file_ok(const struct stat *st)
{
    return S_ISREG(st->st_mode) && st->st_uid == geteuid() &&
           st->st_gid == getegid() && st->st_nlink == 1 &&
           (st->st_mode & 07777u) == 0600u;
}

static bool same_inode(const struct stat *a, const struct stat *b)
{
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino;
}

static bool same_contents(const struct stat *a, const struct stat *b)
{
    return same_inode(a, b) && a->st_size == b->st_size &&
           a->st_mtim.tv_sec == b->st_mtim.tv_sec &&
           a->st_mtim.tv_nsec == b->st_mtim.tv_nsec &&
           a->st_ctim.tv_sec == b->st_ctim.tv_sec &&
           a->st_ctim.tv_nsec == b->st_ctim.tv_nsec;
}

/* Return 1 safe leaf, 0 absent, -1 unsafe or I/O error. Never follow links. */
static int leaf(int directory, const char *name, struct stat *st)
{
    if (fstatat(directory, name, st, AT_SYMLINK_NOFOLLOW) != 0)
        return errno == ENOENT ? 0 : -1;
    return file_ok(st) ? 1 : -1;
}

static bool named_inode(int directory, const char *name, int fd)
{
    struct stat a, b;
    return fstat(fd, &a) == 0 && file_ok(&a) &&
           leaf(directory, name, &b) == 1 && same_inode(&a, &b);
}

/* Pin with O_PATH before opening, so FIFOs/devices are never opened as
 * data files. Reopen only the verified regular inode through procfs.
 */
static int open_existing(int dir, const char *name, int flags)
{
    int pin = openat(dir, name, O_PATH | O_NOFOLLOW | O_CLOEXEC);
    if (pin < 0)
        return -1;
    struct stat before, after;
    int fd = -1;
    char path[64];
    int n = snprintf(path, sizeof path, "/proc/self/fd/%d", pin);
    if (n > 0 && (size_t)n < sizeof path &&
        fstat(pin, &before) == 0 && file_ok(&before)) {
        fd = open(path, flags | O_NONBLOCK | O_CLOEXEC);
        if (fd >= 0 && (fstat(fd, &after) != 0 || !file_ok(&after) ||
                        !same_contents(&before, &after) ||
                        !named_inode(dir, name, fd))) {
            (void)close(fd);
            fd = -1;
        }
    }
    (void)close(pin);
    /* Only the first missing-name lookup may report absence. */
    if (fd < 0)
        errno = EINVAL;
    return fd;
}

static int create_leaf(int dir, const char *name)
{
    int fd = openat(dir, name, O_RDWR | O_CREAT | O_EXCL |
                    O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0)
        return -1;
    if (fchmod(fd, 0600) != 0 || !named_inode(dir, name, fd)) {
        (void)close(fd);
        errno = EINVAL;
        return -1;
    }
    return fd;
}

static bool ready(const struct ngc_store *s)
{
    return s != NULL && s->phase != NGC_STORE_CLOSED &&
           s->phase != NGC_STORE_FAILED &&
           s->directory >= 0 && s->lock >= 0 && directory_ok(s->directory) &&
           named_inode(s->directory, NGC_STORE_LOCK, s->lock);
}

void ngc_store_close(struct ngc_store *s)
{
    if (s == NULL)
        return;
    if (s->lock >= 0)
        (void)close(s->lock);
    if (s->directory >= 0)
        (void)close(s->directory);
    *s = (struct ngc_store)NGC_STORE_INITIALIZER;
}

static bool store_open(struct ngc_store *s, int directory,
                       const struct ngc_config *config, bool existing_only)
{
    if (s == NULL || s->phase != NGC_STORE_CLOSED ||
        s->directory != -1 || s->lock != -1 ||
        !ngc_state_config_valid(config) || !directory_ok(directory))
        return false;
    s->directory = fcntl(directory, F_DUPFD_CLOEXEC, 3);
    if (s->directory < 0)
        return false;
    s->config = *config;
    if (existing_only)
        s->lock = open_existing(s->directory, NGC_STORE_LOCK, O_RDONLY);
    else {
        s->lock = create_leaf(s->directory, NGC_STORE_LOCK);
        if (s->lock < 0 && errno == EEXIST)
            s->lock = open_existing(s->directory, NGC_STORE_LOCK, O_RDWR);
    }
    s->phase = NGC_STORE_UNSCANNED;
    if (s->lock < 0 || flock(s->lock, LOCK_EX | LOCK_NB) != 0 || !ready(s)) {
        ngc_store_close(s);
        return false;
    }
    return true;
}

bool ngc_store_open(struct ngc_store *s, int directory,
                    const struct ngc_config *config)
{
    return store_open(s, directory, config, false);
}

bool ngc_store_check_idle(int directory, const struct ngc_config *config)
{
    struct ngc_store s = NGC_STORE_INITIALIZER;
    struct ngc_group group;
    struct stat temp;
    if (!store_open(&s, directory, config, true))
        return false;
    /* An interrupted write is not evidence of a clean idle shutdown. */
    bool ok = fstatat(s.directory, NGC_STORE_TEMP, &temp, AT_SYMLINK_NOFOLLOW) != 0 &&
              errno == ENOENT && ngc_store_load(&s, &group) == NGC_STORE_OK &&
              !group.active && group.current == 0;
    ngc_store_close(&s);
    return ok;
}

static bool read_exact(int fd, unsigned char *b, size_t size)
{
    size_t off = 0;
    while (off < size) {
        ssize_t n = read(fd, b + off, size - off);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return false;
        off += (size_t)n;
    }
    unsigned char extra;
    ssize_t n;
    do { n = read(fd, &extra, 1); } while (n < 0 && errno == EINTR);
    return n == 0;
}

static enum ngc_store_status fail_load(struct ngc_store *s, enum ngc_store_status status)
{
    if (s != NULL && s->phase != NGC_STORE_CLOSED)
        s->phase = NGC_STORE_FAILED;
    return status;
}

enum ngc_store_status ngc_store_load(struct ngc_store *s, struct ngc_group *out)
{
    if (!ready(s) || s->phase != NGC_STORE_UNSCANNED || out == NULL)
        return fail_load(s, NGC_STORE_ERROR);
    int fd = open_existing(s->directory, NGC_STORE_RECORD, O_RDONLY);
    if (fd < 0) {
        if (errno == ENOENT && ready(s)) {
            s->phase = NGC_STORE_EMPTY;
            return NGC_STORE_MISSING;
        }
        return fail_load(s, NGC_STORE_ERROR);
    }
    unsigned char b[NGC_STATE_MAX_SIZE];
    size_t size = 0;
    struct stat before, after, named;
    bool ok = fstat(fd, &before) == 0 && file_ok(&before) &&
              (before.st_size == (off_t)NGC_STATE_SIZE ||
               before.st_size == (off_t)NGC_STATE_TLS_SIZE) &&
              (size = (size_t)before.st_size) != 0 && read_exact(fd, b, size) &&
              fstat(fd, &after) == 0 && file_ok(&after) &&
              same_contents(&before, &after) &&
              leaf(s->directory, NGC_STORE_RECORD, &named) == 1 &&
              same_contents(&after, &named) && ready(s);
    if (close(fd) != 0 || !ok)
        return fail_load(s, NGC_STORE_ERROR);
    enum ngc_state_result decoded = ngc_state_restore(&s->config, b, size, out);
    if (decoded != NGC_STATE_OK)
        return fail_load(s, decoded == NGC_STATE_MISMATCH ?
                         NGC_STORE_MISMATCH : NGC_STORE_INVALID);
    s->record = after;
    s->phase = NGC_STORE_LOADED;
    return NGC_STORE_OK;
}

static bool write_exact(int fd, const unsigned char *b, size_t size)
{
    size_t off = 0;
    while (off < size) {
        ssize_t n = write(fd, b + off, size - off);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return false;
        off += (size_t)n;
    }
    return true;
}

static bool previous_ok(const struct ngc_store *s)
{
    struct stat st;
    int found = leaf(s->directory, NGC_STORE_RECORD, &st);
    if (s->phase == NGC_STORE_EMPTY)
        return found == 0;
    return found == 1 && same_contents(&s->record, &st);
}

static bool commit(struct ngc_store *s, const struct ngc_group *state,
                   enum ngc_store_phase required)
{
    if (s == NULL || s->phase != required)
        return false;
    if (!ready(s)) {
        s->phase = NGC_STORE_FAILED;
        return false;
    }
    unsigned char b[NGC_STATE_MAX_SIZE];
    const size_t size = ngc_state_record_size(&s->config);
    if (!ngc_state_encode(&s->config, state, b, size))
        return false;
    int dir = s->directory, fd = -1;
    struct stat abandoned, created, written, named;
    bool owns_temp = false, ok = false;

    int temp = leaf(dir, NGC_STORE_TEMP, &abandoned);
    if (!previous_ok(s) || temp < 0)
        goto done;
    if (temp == 1 && unlinkat(dir, NGC_STORE_TEMP, 0) != 0)
        goto done;
    fd = create_leaf(dir, NGC_STORE_TEMP);
    if (fd < 0 || fstat(fd, &created) != 0 || !file_ok(&created))
        goto done;
    owns_temp = true;
    if (!write_exact(fd, b, size) || fsync(fd) != 0 ||
        fstat(fd, &written) != 0 || !file_ok(&written) ||
        written.st_size != (off_t)size ||
        !named_inode(dir, NGC_STORE_TEMP, fd) || !ready(s) ||
        !previous_ok(s))
        goto done;
    /* Close before replacing the old record to catch delayed errors. */
    if (close(fd) != 0) {
        fd = -1;
        goto done;
    }
    fd = -1;
    if (leaf(dir, NGC_STORE_TEMP, &named) != 1 ||
        !same_contents(&written, &named) ||
        !previous_ok(s) || !ready(s) ||
        renameat(dir, NGC_STORE_TEMP, dir, NGC_STORE_RECORD) != 0)
        goto done;
    owns_temp = false;
    if (fsync(dir) != 0 || !ready(s) ||
        leaf(dir, NGC_STORE_RECORD, &named) != 1 ||
        !same_inode(&created, &named) || named.st_size != (off_t)size)
        goto done;
    s->record = named;
    s->phase = NGC_STORE_LOADED;
    ok = true;

done:
    if (fd >= 0)
        (void)close(fd);
    if (owns_temp && leaf(dir, NGC_STORE_TEMP, &named) == 1 &&
        same_inode(&created, &named))
        (void)unlinkat(dir, NGC_STORE_TEMP, 0);
    if (!ok)
        s->phase = NGC_STORE_FAILED;
    return ok;
}

bool ngc_store_create_initial(struct ngc_store *s, const struct ngc_group *state)
{
    return commit(s, state, NGC_STORE_EMPTY);
}

bool ngc_store_save(struct ngc_store *s, const struct ngc_group *state)
{
    return commit(s, state, NGC_STORE_LOADED);
}
