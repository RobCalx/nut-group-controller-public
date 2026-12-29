/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "startup.h"
#include <errno.h>
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static bool trusted(const struct stat *st)
{
    return (st->st_uid == 0 || st->st_uid == geteuid()) &&
           (st->st_mode & 0022) == 0;
}

static bool component(const char *name, size_t n)
{
    return n > 0 && n <= NAME_MAX &&
           !(n == 1 && name[0] == '.') &&
           !(n == 2 && name[0] == '.' && name[1] == '.');
}

static bool valid_path(const char *path)
{
    if (path == NULL || path[0] != '/' || strlen(path) >= PATH_MAX) return false;
    const char *p = path + 1;
    if (*p == '\0') return true;
    for (;;) {
        const char *slash = strchr(p, '/');
        size_t n = slash ? (size_t)(slash - p) : strlen(p);
        if (!component(p, n)) return false;
        if (slash == NULL) return true;
        p = slash + 1;
    }
}

static bool trusted_dir(int fd)
{
    struct stat st;
    return fstat(fd, &st) == 0 && S_ISDIR(st.st_mode) && trusted(&st);
}

static int open_directory(const char *path, bool private_leaf, uid_t owner, gid_t group)
{
    if (!valid_path(path) || (private_leaf && !strcmp(path, "/"))) return -1;
    int fd = open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return -1;
    if (!trusted_dir(fd)) { close(fd); return -1; }
    const char *p = path + 1;
    while (*p) {
        const char *slash = strchr(p, '/');
        size_t n = slash ? (size_t)(slash - p) : strlen(p);
        char name[NAME_MAX + 1];
        memcpy(name, p, n); name[n] = '\0';
        int next = openat(fd, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        close(fd);
        if (next < 0) return -1;
        if (private_leaf && !slash) {
            struct stat s;
            if (fstat(next, &s) != 0 || s.st_uid != owner || s.st_gid != group ||
                (s.st_mode & 07777) != 0700) { close(next); return -1; }
        } else if (!trusted_dir(next)) { close(next); return -1; }
        fd = next;
        if (!slash) break;
        p = slash + 1;
    }
    return fd;
}

int ngc_open_directory(const char *path)
{
    return open_directory(path, false, 0, 0);
}

int ngc_open_private_directory(const char *path, uid_t owner, gid_t group)
{
    return open_directory(path, true, owner, group);
}

static bool read_only_access(int dir, const char *name, int mode)
{
    if (faccessat(dir, name, mode, AT_EACCESS) != 0)
        return false;
    if (faccessat(dir, name, W_OK, AT_EACCESS) == 0)
        return false;
    return errno == EACCES || errno == EROFS;
}

bool ngc_tls_trust_valid(const struct ngc_config *c)
{
    if (!c || c->transport != NGC_TRANSPORT_TLS_REQUIRED ||
        !ngc_config_transport_valid(c) || geteuid() == 0 || getuid() != geteuid())
        return false;
    int fd = ngc_open_directory(c->certpath);
    if (fd < 0) return false;
    if (!read_only_access(fd, ".", R_OK | X_OK)) { close(fd); return false; }
    DIR *dir = fdopendir(fd);
    if (!dir) { close(fd); return false; }
    /* Only the reviewed SQL layout. Refuse legacy DBs, extra entries
     * (including SQLite journals/WAL), symlinks and special files. */
    const char *const files[] = {"cert9.db", "key4.db", "pkcs11.txt"};
    unsigned seen = 0;
    bool ok = true;
    while (ok) {
        errno = 0;
        struct dirent *entry = readdir(dir);
        if (!entry) { ok = errno == 0; break; }
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        size_t i = 0;
        while (i < sizeof files / sizeof files[0] && strcmp(entry->d_name, files[i]))
            ++i;
        if (i == sizeof files / sizeof files[0] || (seen & (1u << i))) {
            ok = false; break;
        }
        struct stat st;
        ok = fstatat(fd, files[i], &st, AT_SYMLINK_NOFOLLOW) == 0 &&
             S_ISREG(st.st_mode) && trusted(&st) && st.st_nlink == 1 &&
             st.st_size > 0 && read_only_access(fd, files[i], R_OK);
        seen |= 1u << i;
    }
    return closedir(dir) == 0 && ok && seen == 7u;
}

bool ngc_load_config(const char *path, struct ngc_config *out,
                     struct ngc_config_diagnostic *diagnostic)
{
    if (diagnostic) *diagnostic = (struct ngc_config_diagnostic){0};
    if (!valid_path(path) || !strcmp(path, "/") || !out) return false;
    const char *leaf = strrchr(path, '/');
    char parent[PATH_MAX];
    size_t n = (size_t)(leaf - path);
    if (!n) n = 1;
    memcpy(parent, path, n); parent[n] = '\0';
    int dir = ngc_open_directory(parent);
    if (dir < 0) return false;
    int ref = openat(dir, leaf + 1, O_PATH | O_NOFOLLOW | O_CLOEXEC);
    close(dir);
    if (ref < 0) return false;
    struct stat before, after;
    bool ok = fstat(ref, &before) == 0 && S_ISREG(before.st_mode) &&
              trusted(&before) && before.st_nlink == 1 &&
              before.st_size >= 0 && before.st_size <= NGC_CONFIG_MAX_BYTES;
    if (!ok) { close(ref); return false; }
    char proc[64];
    int written = snprintf(proc, sizeof proc, "/proc/self/fd/%d", ref);
    int fd = written > 0 && (size_t)written < sizeof proc ?
             open(proc, O_RDONLY | O_CLOEXEC | O_NONBLOCK) : -1;
    close(ref);
    if (fd < 0) return false;
    char data[NGC_CONFIG_MAX_BYTES + 1u];
    size_t used = 0;
    while (used < sizeof data) {
        ssize_t got = read(fd, data + used, sizeof data - used);
        if (got < 0 && errno == EINTR) continue;
        if (got < 0) { ok = false; break; }
        if (!got) break;
        used += (size_t)got;
    }
    ok = ok && used <= NGC_CONFIG_MAX_BYTES && fstat(fd, &after) == 0 &&
         before.st_dev == after.st_dev && before.st_ino == after.st_ino &&
         before.st_size == after.st_size && (uint64_t)after.st_size == used &&
         before.st_mode == after.st_mode && before.st_uid == after.st_uid &&
         before.st_gid == after.st_gid && after.st_nlink == 1 &&
         before.st_ctim.tv_sec == after.st_ctim.tv_sec &&
         before.st_ctim.tv_nsec == after.st_ctim.tv_nsec &&
         before.st_mtim.tv_sec == after.st_mtim.tv_sec &&
         before.st_mtim.tv_nsec == after.st_mtim.tv_nsec;
    if (close(fd) != 0) ok = false;
    struct ngc_config candidate;
    if (!ok || !ngc_config_parse(data, used, &candidate, diagnostic))
        return false;
    *out = candidate;
    return true;
}
