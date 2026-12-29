/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "status_file.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static unsigned passed, failed;
static void check(const char *label, bool ok)
{
    printf("%s: %s\n", label, ok ? "PASS" : "FAIL");
    if (ok) ++passed; else ++failed;
}
static void require(bool ok)
{
    if (!ok) { fprintf(stderr, "Status file fixture failed\n"); exit(2); }
}

int main(void)
{
    char path[] = "build/ngc-status-file.XXXXXX";
    require(mkdtemp(path) != NULL);
    int dir = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    require(dir >= 0);
    uid_t uid = geteuid();
    gid_t gid = getegid();
    const char cfg_text[] = "MODE=TEST\nNUT_SERVER=localhost\nPHYSICAL_UPS=zinto\n"
                           "CONTROL_UPS=control-test\nGROUP 1 900 75\n";
    struct ngc_config cfg;
    require(ngc_config_parse(cfg_text, sizeof cfg_text - 1, &cfg, NULL));
    struct ngc_group g;
    require(ngc_group_init(&g, &cfg.policy));
    struct ngc_status_record r = { .captured_ms = 1000000, .pid = 1234, .start_ticks = 5678 };
    struct ngc_status_record out;
    r.status.phase = NGC_CTRL_STARTUP;
    r.status.running = true;
    r.status.file_group_known = true;
    require(ngc_status_project(&g, r.captured_ms, &r.status.evaluator));
    check("Missing snapshot is unavailable, never initialised by reader",
          ngc_status_file_read(dir, uid, gid, &cfg, r.captured_ms, &out) == NGC_STATUS_FILE_UNAVAILABLE);
    check("Non-private runtime directory rejected by writer and reader",
          fchmod(dir, 0750) == 0 && !ngc_status_file_publish(dir, &cfg, &r) &&
          ngc_status_file_read(dir, uid, gid, &cfg, r.captured_ms, &out) == NGC_STATUS_FILE_INVALID &&
          fchmod(dir, 0700) == 0);
    check("First snapshot atomically published and read",
          ngc_status_file_publish(dir, &cfg, &r) &&
          ngc_status_file_read(dir, uid, gid, &cfg, r.captured_ms, &out) == NGC_STATUS_FILE_OK &&
          out.pid == 1234 && out.start_ticks == 5678);
    struct stat before, after;
    require(fstatat(dir, NGC_STATUS_FILE, &before, 0) == 0);
    check("Private ownership, exact mode and canonical size",
          before.st_uid == uid && before.st_gid == gid &&
          (before.st_mode & 07777) == 0600 && before.st_nlink == 1 &&
          before.st_size == (off_t)NGC_STATUS_RECORD_SIZE);
    int old = openat(dir, NGC_STATUS_FILE, O_RDONLY | O_CLOEXEC);
    require(old >= 0);
    unsigned char bytes[NGC_STATUS_RECORD_SIZE];
    r.captured_ms += 1000;
    check("Replacement changes inode while old reader sees complete snapshot",
          ngc_status_file_publish(dir, &cfg, &r) &&
          fstatat(dir, NGC_STATUS_FILE, &after, 0) == 0 && before.st_ino != after.st_ino &&
          read(old, bytes, sizeof bytes) == (ssize_t)sizeof bytes &&
          ngc_status_record_decode(&cfg, bytes, sizeof bytes, r.captured_ms, &out) == NGC_STATUS_RECORD_OK &&
          out.captured_ms == r.captured_ms - 1000);
    require(close(old) == 0);
    check("New reader sees only complete replacement",
          ngc_status_file_read(dir, uid, gid, &cfg, r.captured_ms, &out) == NGC_STATUS_FILE_OK &&
          out.captured_ms == r.captured_ms);
    check("Stale snapshot reported, not overwritten by reader",
          ngc_status_file_read(dir, uid, gid, &cfg, r.captured_ms + cfg.policy.max_gap_ms + 1, &out) ==
          NGC_STATUS_FILE_STALE);
    struct ngc_config live = cfg;
    live.mode = NGC_MODE_LIVE;
    check("Separate mode mismatch and wrong expected owner refused",
          ngc_status_file_read(dir, uid, gid, &live, r.captured_ms, &out) == NGC_STATUS_FILE_MISMATCH &&
          ngc_status_file_read(dir, uid == 0 ? 1 : 0, gid, &cfg, r.captured_ms, &out) == NGC_STATUS_FILE_INVALID);
    int temp = openat(dir, NGC_STATUS_TEMP, O_CREAT | O_EXCL | O_WRONLY, 0600);
    require(temp >= 0 && close(temp) == 0);
    check("Existing temporary entry never opened or replaced",
          !ngc_status_file_publish(dir, &cfg, &r) &&
          fstatat(dir, NGC_STATUS_TEMP, &after, AT_SYMLINK_NOFOLLOW) == 0 &&
          ngc_status_file_read(dir, uid, gid, &cfg, r.captured_ms, &out) == NGC_STATUS_FILE_OK);
    require(unlinkat(dir, NGC_STATUS_TEMP, 0) == 0);
    require(fchmodat(dir, NGC_STATUS_FILE, 0640, 0) == 0);
    check("Unsafe snapshot permissions rejected",
          !ngc_status_file_publish(dir, &cfg, &r) &&
          ngc_status_file_read(dir, uid, gid, &cfg, r.captured_ms, &out) == NGC_STATUS_FILE_INVALID);
    require(fchmodat(dir, NGC_STATUS_FILE, 0600, 0) == 0);
    require(linkat(dir, NGC_STATUS_FILE, dir, "hardlink", 0) == 0);
    check("Hard-linked snapshot rejected by writer and reader",
          !ngc_status_file_publish(dir, &cfg, &r) &&
          ngc_status_file_read(dir, uid, gid, &cfg, r.captured_ms, &out) == NGC_STATUS_FILE_INVALID);
    require(unlinkat(dir, "hardlink", 0) == 0);
    require(renameat(dir, NGC_STATUS_FILE, dir, "sentinel") == 0 &&
            symlinkat("sentinel", dir, NGC_STATUS_FILE) == 0);
    check("Symlink target refused and sentinel untouched",
          !ngc_status_file_publish(dir, &cfg, &r) &&
          ngc_status_file_read(dir, uid, gid, &cfg, r.captured_ms, &out) == NGC_STATUS_FILE_INVALID &&
          fstatat(dir, "sentinel", &before, 0) == 0 && before.st_size == (off_t)sizeof bytes);
    require(unlinkat(dir, NGC_STATUS_FILE, 0) == 0 &&
            mkfifoat(dir, NGC_STATUS_FILE, 0600) == 0);
    check("FIFO refused without opening data",
          !ngc_status_file_publish(dir, &cfg, &r) &&
          ngc_status_file_read(dir, uid, gid, &cfg, r.captured_ms, &out) == NGC_STATUS_FILE_INVALID);
    require(unlinkat(dir, NGC_STATUS_FILE, 0) == 0 &&
            renameat(dir, "sentinel", dir, NGC_STATUS_FILE) == 0);
    int file = openat(dir, NGC_STATUS_FILE, O_WRONLY | O_CLOEXEC);
    require(file >= 0 && ftruncate(file, 1) == 0 && close(file) == 0);
    check("Truncated record rejected; writer may replace safe damaged file",
          ngc_status_file_read(dir, uid, gid, &cfg, r.captured_ms, &out) == NGC_STATUS_FILE_INVALID &&
          ngc_status_file_publish(dir, &cfg, &r) &&
          ngc_status_file_read(dir, uid, gid, &cfg, r.captured_ms, &out) == NGC_STATUS_FILE_OK);
    require(fstatat(dir, NGC_STATUS_FILE, &before, 0) == 0);
    bool repeated = true;
    for (unsigned i = 0; i < 40; ++i)
        repeated = repeated && ngc_status_file_read(dir, uid, gid, &cfg, r.captured_ms, &out) == NGC_STATUS_FILE_OK;
    check("Repeated reads never replace or write snapshot",
          repeated && fstatat(dir, NGC_STATUS_FILE, &after, 0) == 0 &&
          before.st_ino == after.st_ino &&
          before.st_mtim.tv_sec == after.st_mtim.tv_sec &&
          before.st_mtim.tv_nsec == after.st_mtim.tv_nsec);
    struct ngc_config tls = cfg;
    tls.transport = NGC_TRANSPORT_TLS_REQUIRED;
    strcpy(tls.certpath, "/etc/nut/client-db");
    check("PLAIN status file cannot be read with TLS configuration",
          ngc_status_file_read(dir, uid, gid, &tls, r.captured_ms, &out) == NGC_STATUS_FILE_MISMATCH);
    old = openat(dir, NGC_STATUS_FILE, O_RDONLY | O_CLOEXEC);
    require(old >= 0);
    check("Atomic TLS status replacement writes exact extended size",
          ngc_status_file_publish(dir, &tls, &r) &&
          fstatat(dir, NGC_STATUS_FILE, &after, 0) == 0 &&
          after.st_size == (off_t)NGC_STATUS_RECORD_TLS_SIZE &&
          after.st_ino != before.st_ino && (after.st_mode & 07777) == 0600 &&
          read(old, bytes, sizeof bytes) == (ssize_t)sizeof bytes &&
          ngc_status_record_decode(&cfg, bytes, sizeof bytes, r.captured_ms, &out) == NGC_STATUS_RECORD_OK);
    require(close(old) == 0);
    check("TLS snapshot reads only with matching transport identity",
          ngc_status_file_read(dir, uid, gid, &tls, r.captured_ms, &out) == NGC_STATUS_FILE_OK &&
          out.pid == r.pid && ngc_status_file_read(dir, uid, gid, &cfg, r.captured_ms, &out) == NGC_STATUS_FILE_MISMATCH);
    struct ngc_config changed = tls;
    strcpy(changed.certpath, "/etc/nut/other");
    check("TLS status file rejects different trust path and stale snapshot",
          ngc_status_file_read(dir, uid, gid, &changed, r.captured_ms, &out) == NGC_STATUS_FILE_MISMATCH &&
          ngc_status_file_read(dir, uid, gid, &tls, r.captured_ms + tls.policy.max_gap_ms + 1, &out) == NGC_STATUS_FILE_STALE);
    check("PLAIN can atomically replace an extended TLS diagnostic",
          ngc_status_file_publish(dir, &cfg, &r) &&
          fstatat(dir, NGC_STATUS_FILE, &after, 0) == 0 &&
          after.st_size == (off_t)NGC_STATUS_RECORD_SIZE &&
          ngc_status_file_read(dir, uid, gid, &cfg, r.captured_ms, &out) == NGC_STATUS_FILE_OK);
    require(unlinkat(dir, NGC_STATUS_FILE, 0) == 0 && close(dir) == 0 && rmdir(path) == 0);
    printf("Status file summary: %u passed, %u failed\n", passed, failed);
    return failed != 0;
}
