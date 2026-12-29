/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "state_store.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static unsigned passed, failed;
static enum { NONE, FULL, SHORT, FILE_SYNC, DIR_SYNC, RENAME } fault;
static unsigned writes;
ssize_t __real_write(int fd, const void *buf, size_t size);
int __real_fsync(int fd);
int __real_renameat(int olddir, const char *old, int newdir, const char *newname);
ssize_t __wrap_write(int fd, const void *buf, size_t size)
{
    if (fault == FULL) {
        errno = ENOSPC;
        return -1;
    }
    if (fault == SHORT) {
        if (writes++ == 0) {
            errno = EINTR;
            return -1;
        }
        if (size > 17)
            size = 17;
    }
    return __real_write(fd, buf, size);
}
int __wrap_fsync(int fd)
{
    struct stat st;
    if (fstat(fd, &st) == 0 &&
        ((fault == DIR_SYNC && S_ISDIR(st.st_mode)) ||
         (fault == FILE_SYNC && S_ISREG(st.st_mode)))) {
        errno = EIO;
        return -1;
    }
    return __real_fsync(fd);
}
int __wrap_renameat(int olddir, const char *old, int newdir, const char *newname)
{
    if (fault == RENAME) {
        errno = EIO;
        return -1;
    }
    return __real_renameat(olddir, old, newdir, newname);
}

static void check(const char *name, bool ok)
{
    printf("%s: %s\n", name, ok ? "PASS" : "FAIL");
    if (ok) ++passed;
    else ++failed;
}
static void require(bool ok)
{
    if (!ok) {
        perror("Fixture setup");
        exit(EXIT_FAILURE);
    }
}
static void put(int dir, const char *name, const void *data, size_t size)
{
    int fd = openat(dir, name, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    require(fd >= 0);
    require(fchmod(fd, 0600) == 0);
    require(write(fd, data, size) == (ssize_t)size);
    require(close(fd) == 0);
}
static bool reopen(struct ngc_store *s, int dir, const struct ngc_config *c,
                   unsigned group)
{
    struct ngc_group got = {0};
    ngc_store_close(s);
    return ngc_store_open(s, dir, c) &&
           ngc_store_load(s, &got) == NGC_STORE_OK &&
           got.current == group && got.known && !got.seen && got.online_ms == 0;
}
static bool rejects(int dir, const struct ngc_config *c)
{
    struct ngc_store s = NGC_STORE_INITIALIZER;
    struct ngc_group got = {0};
    bool ok = ngc_store_open(&s, dir, c) &&
              ngc_store_load(&s, &got) != NGC_STORE_OK &&
              s.phase == NGC_STORE_FAILED &&
              !ngc_store_create_initial(&s, &got);
    ngc_store_close(&s);
    return ok;
}

int main(void)
{
    const char cfg[] = "NUT_SERVER=localhost\nPHYSICAL_UPS=zinto\nCONTROL_UPS=control\n"
                       "MODE=TEST\nGROUP 1 60 90\nGROUP 2 300 75\n";
    struct ngc_config c = {0};
    struct ngc_group idle = {0}, active = {0}, got = {0};
    require(ngc_config_parse(cfg, strlen(cfg), &c, NULL));
    require(ngc_group_init(&idle, &c.policy) && ngc_group_init(&active, &c.policy));
    (void)ngc_group_step(&idle, 0, (struct ngc_sample){ NGC_POWER_ONLINE, true, 10000 });
    (void)ngc_group_step(&active, 0, (struct ngc_sample){ NGC_POWER_BATTERY, true, 7500 });
    require(active.current == 2 && idle.known);
    char path[] = "build/ngc-store.XXXXXX";
    require(mkdtemp(path) != NULL);
    int dir = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    require(dir >= 0);
    struct ngc_store s = NGC_STORE_INITIALIZER, other = NGC_STORE_INITIALIZER;
    struct stat before, after;
    puts("Persistent controller state store tests");

    require(fchmod(dir, 0770) == 0);
    check("Writable group directory rejected", !ngc_store_open(&s, dir, &c));
    require(fchmod(dir, 0700) == 0);
    int pin = open(path, O_PATH | O_DIRECTORY | O_CLOEXEC);
    require(pin >= 0);
    check("O_PATH directory rejected", !ngc_store_open(&s, pin, &c));
    require(close(pin) == 0);
    check("Idle inspection refuses absent lock without creating it",
          !ngc_store_check_idle(dir, &c) &&
          fstatat(dir, NGC_STORE_LOCK, &before, AT_SYMLINK_NOFOLLOW) != 0 && errno == ENOENT);
    check("Private directory opens", ngc_store_open(&s, dir, &c));
    require(s.phase == NGC_STORE_UNSCANNED);
    check("Cannot save before loading", !ngc_store_save(&s, &idle));
    check("Second writer excluded", !ngc_store_open(&other, dir, &c));
    fflush(stdout);
    pid_t pid = fork();
    require(pid >= 0);
    if (pid == 0) {
        ngc_store_close(&s);
        _exit(ngc_store_open(&other, dir, &c) ? 1 : 0);
    }
    int status;
    require(waitpid(pid, &status, 0) == pid);
    check("Independent process excluded", WIFEXITED(status) && WEXITSTATUS(status) == 0);
    got = active;
    check("Missing state distinct and output preserved",
          ngc_store_load(&s, &got) == NGC_STORE_MISSING && got.current == 2);
    check("Missing record cannot be implicitly replaced by save",
          !ngc_store_save(&s, &idle));
    check("Explicit initial state committed", ngc_store_create_initial(&s, &idle));
    check("Initial creation cannot be repeated", !ngc_store_create_initial(&s, &active));
    require(fstatat(dir, NGC_STORE_RECORD, &before, 0) == 0);
    check("Record is private and exact size", S_ISREG(before.st_mode) &&
          (before.st_mode & 07777u) == 0600 && before.st_nlink == 1 &&
          before.st_uid == geteuid() && before.st_gid == getegid() &&
          before.st_size == NGC_STATE_SIZE);
    check("Idle inspection refuses held lock", !ngc_store_check_idle(dir, &c));
    ngc_store_close(&s);
    check("Idle inspection accepts matching idle record", ngc_store_check_idle(dir, &c));
    put(dir, NGC_STORE_TEMP, "abandoned", 9);
    check("Idle inspection refuses unfinished write", !ngc_store_check_idle(dir, &c));
    require(unlinkat(dir, NGC_STORE_TEMP, 0) == 0);
    require(reopen(&s, dir, &c, 0));
    int old = openat(dir, NGC_STORE_RECORD, O_RDONLY | O_CLOEXEC);
    require(old >= 0);
    check("Active group committed", ngc_store_save(&s, &active));
    unsigned char bytes[NGC_STATE_SIZE];
    require(read(old, bytes, sizeof bytes) == (ssize_t)sizeof bytes);
    require(fstatat(dir, NGC_STORE_RECORD, &after, 0) == 0);
    check("Atomic replacement preserves open old inode", before.st_ino != after.st_ino &&
          ngc_state_restore(&c, bytes, sizeof bytes, &got) == NGC_STATE_OK &&
          got.current == 0);
    require(close(old) == 0);
    ngc_store_close(&s);
    check("Idle inspection refuses active record", !ngc_store_check_idle(dir, &c));
    check("Reopen restores durable group without old timing", reopen(&s, dir, &c, 2));
    require(fstatat(dir, NGC_STORE_LOCK, &before, 0) == 0);
    check("Stable lock inode reused on reopen", reopen(&s, dir, &c, 2) &&
          fstatat(dir, NGC_STORE_LOCK, &after, 0) == 0 &&
          before.st_ino == after.st_ino);
    put(dir, NGC_STORE_TEMP, "abandoned", 9);
    check("Abandoned safe temporary file replaced", ngc_store_save(&s, &active) &&
          fstatat(dir, NGC_STORE_TEMP, &after, AT_SYMLINK_NOFOLLOW) != 0 && errno == ENOENT);
    require(symlinkat(NGC_STORE_RECORD, dir, NGC_STORE_TEMP) == 0);
    check("Unsafe temporary symlink poisons store", !ngc_store_save(&s, &idle) &&
          s.phase == NGC_STORE_FAILED && !ngc_store_save(&s, &idle));
    require(unlinkat(dir, NGC_STORE_TEMP, 0) == 0);
    require(reopen(&s, dir, &c, 2));
    fault = FULL;
    bool ok = !ngc_store_save(&s, &idle);
    fault = NONE;
    check("Disk-full failure preserves old record and poisons store",
          ok && s.phase == NGC_STORE_FAILED && reopen(&s, dir, &c, 2));
    fault = SHORT;
    writes = 0;
    ok = ngc_store_save(&s, &idle);
    fault = NONE;
    check("Interrupted and short writes complete", ok && writes > 2 && reopen(&s, dir, &c, 0));
    require(ngc_store_save(&s, &active));
    fault = FILE_SYNC;
    ok = !ngc_store_save(&s, &idle);
    fault = NONE;
    check("File fsync failure keeps prior group", ok && s.phase == NGC_STORE_FAILED &&
          reopen(&s, dir, &c, 2));
    fault = RENAME;
    ok = !ngc_store_save(&s, &idle);
    fault = NONE;
    check("Rename failure keeps prior group", ok && s.phase == NGC_STORE_FAILED &&
          reopen(&s, dir, &c, 2));
    fault = DIR_SYNC;
    ok = !ngc_store_save(&s, &idle);
    fault = NONE;
    check("Directory fsync failure never reports success", ok && s.phase == NGC_STORE_FAILED &&
          !ngc_store_save(&s, &active) && reopen(&s, dir, &c, 0));
    require(ngc_store_save(&s, &active));
    require(fchmodat(dir, NGC_STORE_LOCK, 0640, 0) == 0);
    check("Unsafe live lock poisons store", !ngc_store_save(&s, &idle) &&
          s.phase == NGC_STORE_FAILED);
    require(fchmodat(dir, NGC_STORE_LOCK, 0600, 0) == 0);
    check("Repair cannot unblock poisoned handle", !ngc_store_save(&s, &idle));
    require(reopen(&s, dir, &c, 2));
    require(renameat(dir, NGC_STORE_LOCK, dir, "old-lock") == 0);
    put(dir, NGC_STORE_LOCK, "", 0);
    check("Lock inode replacement detected", !ngc_store_save(&s, &idle) &&
          s.phase == NGC_STORE_FAILED);
    ngc_store_close(&s);
    require(unlinkat(dir, "old-lock", 0) == 0);
    require(reopen(&s, dir, &c, 2));
    require(ngc_state_encode(&c, &active, bytes, sizeof bytes));
    require(unlinkat(dir, NGC_STORE_RECORD, 0) == 0);
    put(dir, NGC_STORE_RECORD, bytes, sizeof bytes);
    check("Unexpected record replacement rejected", !ngc_store_save(&s, &idle) &&
          s.phase == NGC_STORE_FAILED);
    ngc_store_close(&s);
    struct ngc_config different = c;
    different.policy.rules[0].time_ms++;
    check("Policy mismatch cannot overwrite existing state", rejects(dir, &different));
    require(fchmodat(dir, NGC_STORE_RECORD, 0640, 0) == 0);
    check("Unsafe record mode rejected", rejects(dir, &c));
    require(fchmodat(dir, NGC_STORE_RECORD, 0600, 0) == 0);
    require(linkat(dir, NGC_STORE_RECORD, dir, "linked", 0) == 0);
    check("Hard-linked record rejected", rejects(dir, &c));
    require(unlinkat(dir, "linked", 0) == 0);
    require(unlinkat(dir, NGC_STORE_RECORD, 0) == 0);
    require(symlinkat(NGC_STORE_LOCK, dir, NGC_STORE_RECORD) == 0);
    check("Symlink record rejected", rejects(dir, &c));
    require(unlinkat(dir, NGC_STORE_RECORD, 0) == 0);
    require(mkfifoat(dir, NGC_STORE_RECORD, 0600) == 0);
    check("FIFO record rejected without opening", rejects(dir, &c));
    require(unlinkat(dir, NGC_STORE_RECORD, 0) == 0);
    put(dir, NGC_STORE_RECORD, bytes, sizeof bytes - 1);
    check("Truncated record rejected", rejects(dir, &c));
    require(unlinkat(dir, NGC_STORE_RECORD, 0) == 0);
    bytes[0] ^= 1u;
    put(dir, NGC_STORE_RECORD, bytes, sizeof bytes);
    check("Corrupt record rejected", rejects(dir, &c));
    require(unlinkat(dir, NGC_STORE_RECORD, 0) == 0);
    require(fchmodat(dir, NGC_STORE_LOCK, 0640, 0) == 0);
    check("Unsafe lock mode rejected", !ngc_store_open(&s, dir, &c));
    require(unlinkat(dir, NGC_STORE_LOCK, 0) == 0);
    require(symlinkat("absent", dir, NGC_STORE_LOCK) == 0);
    check("Symlink lock rejected", !ngc_store_open(&s, dir, &c));
    require(unlinkat(dir, NGC_STORE_LOCK, 0) == 0);
    check("Clean fixture reacquires lock", ngc_store_open(&s, dir, &c) &&
          ngc_store_load(&s, &got) == NGC_STORE_MISSING &&
          ngc_store_create_initial(&s, &idle));
    ngc_store_close(&s);
    struct ngc_config tls = c;
    tls.transport = NGC_TRANSPORT_TLS_REQUIRED;
    strcpy(tls.certpath, "/etc/nut/client-db");
    check("Existing PLAIN record blocks TLS without changing file", rejects(dir, &tls) &&
          fstatat(dir, NGC_STORE_RECORD, &before, 0) == 0 && before.st_size == NGC_STATE_SIZE);
    require(unlinkat(dir, NGC_STORE_RECORD, 0) == 0);
    check("Fresh isolated TLS store writes exact v3 size",
          ngc_store_open(&s, dir, &tls) && ngc_store_load(&s, &got) == NGC_STORE_MISSING &&
          ngc_store_create_initial(&s, &idle) &&
          fstatat(dir, NGC_STORE_RECORD, &before, 0) == 0 && before.st_size == NGC_STATE_TLS_SIZE);
    require(ngc_store_save(&s, &active));
    check("TLS store restart restores active event", reopen(&s, dir, &tls, 2));
    ngc_store_close(&s);
    check("TLS active record blocks PLAIN reopening", rejects(dir, &c));
    struct ngc_config other_tls = tls;
    strcpy(other_tls.certpath, "/etc/nut/other-db");
    check("TLS active record blocks changed trust path", rejects(dir, &other_tls));
    check("Refused transport changes retain original v3 event", reopen(&s, dir, &tls, 2));
    ngc_store_close(&s);
    require(unlinkat(dir, NGC_STORE_RECORD, 0) == 0);
    require(unlinkat(dir, NGC_STORE_LOCK, 0) == 0);
    require(close(dir) == 0);
    check("Temporary fixture removed", rmdir(path) == 0);
    printf("\nState store summary: %u passed, %u failed\n", passed, failed);
    return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
