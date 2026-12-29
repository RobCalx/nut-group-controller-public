/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "controller.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static unsigned passed, failed;
static enum { NONE, STATE_SYNC, PUBLISH_SYNC, PUBLISH_RENAME, STATE_DIR_SYNC } fault;
static ino_t state_dir_ino;
static bool state_committed, ordered, check_order;
int __real_fsync(int fd);
int __real_renameat(int olddir, const char *old, int newdir, const char *name);
int __wrap_fsync(int fd)
{
    struct stat st;
    if (fstat(fd, &st) == 0) {
        bool is_state_dir = S_ISDIR(st.st_mode) && st.st_ino == state_dir_ino;
        if ((fault == STATE_SYNC && S_ISREG(st.st_mode) && (st.st_mode & 0777) == 0600) ||
            (fault == PUBLISH_SYNC && S_ISREG(st.st_mode) && (st.st_mode & 0777) == 0640) ||
            (fault == STATE_DIR_SYNC && is_state_dir)) {
            errno = EIO; return -1;
        }
        int result = __real_fsync(fd);
        if (result == 0 && is_state_dir) state_committed = true;
        return result;
    }
    return __real_fsync(fd);
}
int __wrap_renameat(int olddir, const char *old, int newdir, const char *name)
{
    if (!strcmp(name, NGC_PUBLISH_FILE) || !strcmp(name, NGC_PUBLISH_LIVE_FILE)) {
        if (check_order && !state_committed) ordered = false;
        if (fault == PUBLISH_RENAME) { errno = EIO; return -1; }
    }
    return __real_renameat(olddir, old, newdir, name);
}

static void check(const char *label, bool ok)
{
    printf("%s: %s\n", label, ok ? "PASS" : "FAIL");
    if (ok) ++passed; else ++failed;
}
static void require(bool ok)
{
    if (!ok) { perror("Controller fixture"); exit(2); }
}
struct fixture {
    char path[64];
    int root, state, pub;
    struct ngc_config config;
    struct ngc_controller ctrl;
};
static void put(int dir, const char *name, const char *data, mode_t mode)
{
    int fd = openat(dir, name, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    require(fd >= 0);
    require(fchmod(fd, mode) == 0);
    require(write(fd, data, strlen(data)) == (ssize_t)strlen(data));
    require(close(fd) == 0);
}
static void fixture_init(struct fixture *f, unsigned group)
{
    const char cfg[] = "NUT_SERVER=localhost\nPHYSICAL_UPS=zinto\nCONTROL_UPS=control\n"
                       "MODE=TEST\nGROUP 1 2 90\nGROUP 2 5 75\nGROUP 3 10 50\n";
    *f = (struct fixture){ .ctrl = NGC_CONTROLLER_INITIALIZER };
    strcpy(f->path, "build/ngc-controller.XXXXXX");
    require(mkdtemp(f->path) != NULL);
    f->root = open(f->path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    require(f->root >= 0);
    require(mkdirat(f->root, "state", 0700) == 0);
    require(mkdirat(f->root, "publish", 0700) == 0);
    f->state = openat(f->root, "state", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    f->pub = openat(f->root, "publish", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    require(f->state >= 0 && f->pub >= 0 && fchmod(f->pub, 02750) == 0);
    struct stat st;
    require(fstat(f->state, &st) == 0);
    state_dir_ino = st.st_ino;
    require(ngc_config_parse(cfg, strlen(cfg), &f->config, NULL));
    char data[256];
    require(ngc_publish_format(group, data, sizeof data));
    put(f->pub, NGC_PUBLISH_FILE, data, 0640);
    state_committed = false;
    ordered = true;
    check_order = true;
}
static bool remove_leaf(int fd, const char *name)
{
    return unlinkat(fd, name, 0) == 0 || errno == ENOENT;
}
static void fixture_destroy(struct fixture *f)
{
    ngc_controller_close(&f->ctrl);
    require(remove_leaf(f->state, NGC_STORE_RECORD) &&
            remove_leaf(f->state, NGC_STORE_LOCK) &&
            remove_leaf(f->state, NGC_STORE_TEMP));
    require(remove_leaf(f->pub, NGC_PUBLISH_FILE) &&
            remove_leaf(f->pub, NGC_PUBLISH_LOCK) &&
            remove_leaf(f->pub, NGC_PUBLISH_TEMP) &&
            remove_leaf(f->pub, NGC_PUBLISH_LIVE_FILE) &&
            remove_leaf(f->pub, NGC_PUBLISH_LIVE_LOCK) &&
            remove_leaf(f->pub, NGC_PUBLISH_LIVE_TEMP));
    require(close(f->state) == 0 && close(f->pub) == 0);
    require(unlinkat(f->root, "state", AT_REMOVEDIR) == 0);
    require(unlinkat(f->root, "publish", AT_REMOVEDIR) == 0);
    require(close(f->root) == 0 && rmdir(f->path) == 0);
}
static bool open_ctrl(struct fixture *f, bool initialise, uint64_t timeout)
{
    return ngc_controller_open(&f->ctrl, &f->config, f->state, f->pub,
                               getegid(), initialise, timeout);
}
static enum ngc_controller_result observe(struct fixture *f, uint64_t now,
                                           const char *power, const char *charge,
                                           unsigned group)
{
    char g[16];
    struct ngc_nut_snapshot s;
    require(snprintf(g, sizeof g, "%u", group) > 0);
    require(ngc_nut_parse(power, charge, g, &s));
    return ngc_controller_observe(&f->ctrl, now, &s);
}
static bool file_group(struct fixture *f, unsigned group)
{
    char expected[256], actual[256];
    require(ngc_publish_format(group, expected, sizeof expected));
    int fd = openat(f->pub, f->config.mode == NGC_MODE_LIVE ?
                    NGC_PUBLISH_LIVE_FILE : NGC_PUBLISH_FILE, O_RDONLY | O_CLOEXEC);
    require(fd >= 0);
    ssize_t n = read(fd, actual, sizeof actual);
    require(close(fd) == 0);
    return n == (ssize_t)strlen(expected) && !memcmp(actual, expected, (size_t)n);
}
static bool stored(struct fixture *f, unsigned group, bool active, uint64_t time)
{
    unsigned char b[NGC_STATE_SIZE];
    int fd = openat(f->state, NGC_STORE_RECORD, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    ssize_t n = read(fd, b, sizeof b);
    require(close(fd) == 0);
    struct ngc_group got;
    return n == (ssize_t)sizeof b &&
           ngc_state_restore(&f->config, b, sizeof b, &got) == NGC_STATE_OK &&
           got.current == group && got.active == active && got.battery_ms == time;
}
static bool missing(struct fixture *f)
{
    struct stat st;
    return fstatat(f->state, NGC_STORE_RECORD, &st, AT_SYMLINK_NOFOLLOW) != 0 &&
           errno == ENOENT;
}
static void start_idle(struct fixture *f)
{
    require(open_ctrl(f, true, 15000));
    require(observe(f, 0, "OL", "100", 0) == NGC_CTRL_CHECKPOINTED);
}
static void start_active(struct fixture *f)
{
    start_idle(f);
    require(observe(f, 1000, "OB", "75", 0) == NGC_CTRL_PUBLISHED);
    require(observe(f, 1001, "OB", "75", 2) == NGC_CTRL_CONFIRMED);
}
static void online_until(struct fixture *f, uint64_t start, uint64_t end, unsigned group)
{
    for (uint64_t t = start; t <= end; t += 10000)
        require(observe(f, t, "OL", "100", group) == NGC_CTRL_UNCHANGED);
}
int main(void)
{
    struct fixture f;
    fixture_init(&f, 0);
    check("Missing state requires explicit initialisation permission",
          !open_ctrl(&f, false, 15000) && f.ctrl.fault == NGC_CTRL_RECONCILE &&
          missing(&f) && file_group(&f, 0));
    ngc_controller_close(&f.ctrl);
    require(open_ctrl(&f, true, 15000));
    check("Unavailable startup creates no record",
          ngc_controller_observe(&f.ctrl, 0, NULL) == NGC_CTRL_WAIT_STARTUP && missing(&f));
    check("Active startup cannot initialise an unknown event",
          observe(&f, 1000, "OB", "50", 0) == NGC_CTRL_WAIT_STARTUP &&
          missing(&f) && file_group(&f, 0));
    check("Fresh initial mains and zero establish durable idle",
          observe(&f, 2000, "OL", "100", 0) == NGC_CTRL_CHECKPOINTED &&
          stored(&f, 0, false, 0));
    state_committed = false;
    check("Battery threshold commits durable group before file rename",
          observe(&f, 3000, "OB", "75", 0) == NGC_CTRL_PUBLISHED &&
          ordered && state_committed && stored(&f, 2, true, 0) &&
          file_group(&f, 2) && f.ctrl.confirmed_group == 0);
    check("Old advertised group cannot confirm or cause further escalation",
          observe(&f, 4000, "OB", "0", 0) == NGC_CTRL_WAIT_READBACK &&
          file_group(&f, 2) && f.ctrl.state.current == 2);
    check("Communication failure while awaiting readback waits without resetting",
          ngc_controller_observe(&f.ctrl, 4500, NULL) == NGC_CTRL_WAIT_READBACK &&
          f.ctrl.state.current == 2);
    check("Fresh matching group confirms publication",
          observe(&f, 5000, "OB", "75", 2) == NGC_CTRL_CONFIRMED &&
          f.ctrl.confirmed_group == 2 && f.ctrl.phase == NGC_CTRL_READY);
    check("Confirmed battery interval checkpointed",
          observe(&f, 6000, "OB", "75", 2) == NGC_CTRL_CHECKPOINTED &&
          stored(&f, 2, true, 1000));
    check("Higher charge group skips directly to highest qualifying threshold",
          observe(&f, 7000, "OB", "50", 2) == NGC_CTRL_PUBLISHED &&
          stored(&f, 3, true, 2000) && file_group(&f, 3));
    require(observe(&f, 7001, "OB", "50", 3) == NGC_CTRL_CONFIRMED);
    uint64_t saved_time = f.ctrl.state.battery_ms;
    online_until(&f, 8000, 28000, 3);
    check("Short mains recovery freezes reached group and battery time",
          f.ctrl.state.current == 3 && f.ctrl.state.battery_ms == saved_time &&
          stored(&f, 3, true, saved_time));
    check("Battery return resumes old event without online time",
          observe(&f, 29000, "OB", "100", 3) == NGC_CTRL_UNCHANGED &&
          f.ctrl.state.battery_ms == saved_time);
    online_until(&f, 30000, 320000, 3);
    check("299.999 seconds recovery cannot reset",
          observe(&f, 329999, "OL", "100", 3) == NGC_CTRL_UNCHANGED &&
          file_group(&f, 3));
    state_committed = false;
    check("Exactly 300 seconds confirms durable reset before publication",
          observe(&f, 330000, "OL", "100", 3) == NGC_CTRL_PUBLISHED &&
          stored(&f, 0, false, 0) && file_group(&f, 0) && ordered && state_committed);
    check("Reset read-back confirms group zero",
          observe(&f, 330001, "OL", "100", 0) == NGC_CTRL_CONFIRMED &&
          f.ctrl.confirmed_group == 0);
    check("New outage can raise groups again",
          observe(&f, 331000, "OB", "90", 0) == NGC_CTRL_PUBLISHED &&
          file_group(&f, 1));
    fixture_destroy(&f);

    fixture_init(&f, 0);
    start_idle(&f);
    check("Missing charge still starts active group-zero event",
          observe(&f, 1000, "OB", NULL, 0) == NGC_CTRL_CHECKPOINTED &&
          stored(&f, 0, true, 0));
    check("Time threshold not reached one millisecond early",
          observe(&f, 2999, "OB", NULL, 0) == NGC_CTRL_CHECKPOINTED &&
          file_group(&f, 0));
    check("Time threshold reached with no usable charge",
          observe(&f, 3000, "OB", NULL, 0) == NGC_CTRL_PUBLISHED &&
          stored(&f, 1, true, 2000) && file_group(&f, 1));
    require(observe(&f, 3001, "OB", NULL, 1) == NGC_CTRL_CONFIRMED);
    ngc_controller_close(&f.ctrl);
    check("Matching active state and file restore without replay",
          open_ctrl(&f, false, 15000) &&
          observe(&f, 0, "OB", NULL, 1) == NGC_CTRL_UNCHANGED &&
          f.ctrl.state.battery_ms == 2001 && file_group(&f, 1));
    check("Wrong observed group after startup blocks updates",
          observe(&f, 1, "OB", "0", 2) == NGC_CTRL_ERROR &&
          f.ctrl.fault == NGC_CTRL_RECONCILE && file_group(&f, 1));
    fixture_destroy(&f);

    fixture_init(&f, 0);
    start_idle(&f);
    fault = STATE_SYNC;
    bool ok = observe(&f, 1000, "OB", "75", 0) == NGC_CTRL_ERROR;
    fault = NONE;
    check("Failed state fsync inhibits file publication", ok &&
          f.ctrl.fault == NGC_CTRL_STORAGE && stored(&f, 0, false, 0) &&
          file_group(&f, 0));
    check("Blocked controller cannot retry after fault disappears",
          observe(&f, 2000, "OB", "50", 0) == NGC_CTRL_ERROR && file_group(&f, 0));
    fixture_destroy(&f);

    fixture_init(&f, 0);
    start_idle(&f);
    fault = STATE_DIR_SYNC;
    ok = observe(&f, 1000, "OB", "75", 0) == NGC_CTRL_ERROR;
    fault = NONE;
    check("State directory fsync error inhibits publisher even after rename",
          ok && f.ctrl.fault == NGC_CTRL_STORAGE && file_group(&f, 0));
    ngc_controller_close(&f.ctrl);
    check("Interrupted durable state/file mismatch requires explicit reconciliation",
          !open_ctrl(&f, false, 15000) && f.ctrl.fault == NGC_CTRL_RECONCILE &&
          file_group(&f, 0));
    fixture_destroy(&f);

    fixture_init(&f, 0);
    start_idle(&f);
    fault = PUBLISH_RENAME;
    ok = observe(&f, 1000, "OB", "75", 0) == NGC_CTRL_ERROR;
    fault = NONE;
    check("Publication failure preserves committed event but not false readback",
          ok && f.ctrl.fault == NGC_CTRL_PUBLICATION && stored(&f, 2, true, 0) &&
          file_group(&f, 0));
    ngc_controller_close(&f.ctrl);
    check("Publication failure is not automatically replayed on restart",
          !open_ctrl(&f, false, 15000) && f.ctrl.fault == NGC_CTRL_RECONCILE &&
          file_group(&f, 0));
    fixture_destroy(&f);

    fixture_init(&f, 0);
    start_idle(&f);
    fault = PUBLISH_SYNC;
    ok = observe(&f, 1000, "OB", "75", 0) == NGC_CTRL_ERROR;
    fault = NONE;
    check("Publisher fsync failure blocks after state commit",
          ok && f.ctrl.fault == NGC_CTRL_PUBLICATION && stored(&f, 2, true, 0) &&
          file_group(&f, 0));
    fixture_destroy(&f);

    fixture_init(&f, 0);
    start_idle(&f);
    require(observe(&f, 1000, "OB", "75", 0) == NGC_CTRL_PUBLISHED);
    check("Readback deadline not extended by stale observations",
          observe(&f, 15999, "OB", "75", 0) == NGC_CTRL_WAIT_READBACK &&
          f.ctrl.deadline_ms == 16000);
    check("Matching readback at exact deadline is rejected",
          observe(&f, 16000, "OB", "75", 2) == NGC_CTRL_ERROR &&
          f.ctrl.fault == NGC_CTRL_TIMEOUT && file_group(&f, 2));
    ngc_controller_close(&f.ctrl);
    check("Matching durable group can be reconciled after restart without replay",
          open_ctrl(&f, false, 15000) &&
          observe(&f, 0, "OB", "75", 2) == NGC_CTRL_UNCHANGED &&
          f.ctrl.confirmed_group == 2);
    fixture_destroy(&f);

    fixture_init(&f, 0);
    start_idle(&f);
    require(observe(&f, 1000, "OB", "75", 0) == NGC_CTRL_PUBLISHED);
    check("Unexpected advertised group during pending confirmation blocks",
          observe(&f, 1001, "OB", "50", 3) == NGC_CTRL_ERROR &&
          f.ctrl.fault == NGC_CTRL_RECONCILE && file_group(&f, 2));
    fixture_destroy(&f);

    fixture_init(&f, 0);
    start_idle(&f);
    require(observe(&f, 1000, "OB", "75", 0) == NGC_CTRL_PUBLISHED);
    check("Deadline can expire without any NUT observation",
          ngc_controller_tick(&f.ctrl, 15999) &&
          !ngc_controller_tick(&f.ctrl, 16000) && f.ctrl.fault == NGC_CTRL_TIMEOUT);
    fixture_destroy(&f);

    fixture_init(&f, 0);
    start_active(&f);
    online_until(&f, 2000, 292000, 2);
    require(ngc_controller_observe(&f.ctrl, 301999, NULL) == NGC_CTRL_UNCHANGED);
    check("Loss near reset interrupts recovery streak",
          observe(&f, 302000, "OL", "100", 2) == NGC_CTRL_UNCHANGED &&
          file_group(&f, 2));
    online_until(&f, 312000, 592000, 2);
    fault = STATE_SYNC;
    ok = observe(&f, 602000, "OL", "100", 2) == NGC_CTRL_ERROR;
    fault = NONE;
    check("Failed durable reset leaves old group in file and storage",
          ok && f.ctrl.fault == NGC_CTRL_STORAGE && file_group(&f, 2) &&
          stored(&f, 2, true, 1));
    fixture_destroy(&f);

    fixture_init(&f, 0);
    start_idle(&f);
    require(ngc_controller_tick(&f.ctrl, 1000));
    check("Backwards monotonic clock blocks",
          observe(&f, 999, "OB", "50", 0) == NGC_CTRL_ERROR &&
          f.ctrl.fault == NGC_CTRL_CLOCK && file_group(&f, 0));
    fixture_destroy(&f);

    fixture_init(&f, 0);
    start_idle(&f);
    check("Readback deadline overflow blocks before state commit",
          observe(&f, UINT64_MAX - 100, "OB", "50", 0) == NGC_CTRL_ERROR &&
          f.ctrl.fault == NGC_CTRL_CLOCK && stored(&f, 0, false, 0) && file_group(&f, 0));
    fixture_destroy(&f);

    fixture_init(&f, 2);
    check("Missing state with nonzero file cannot initialise",
          !open_ctrl(&f, true, 15000) && f.ctrl.fault == NGC_CTRL_RECONCILE &&
          missing(&f) && file_group(&f, 2));
    fixture_destroy(&f);

    fixture_init(&f, 0);
    f.config.mode = NGC_MODE_LIVE;
    check("LIVE refuses TEST publication without creating state",
          !open_ctrl(&f, true, 15000) && f.ctrl.fault == NGC_CTRL_PUBLICATION && missing(&f));
    ngc_controller_close(&f.ctrl);
    require(renameat(f.pub, NGC_PUBLISH_FILE, f.pub, NGC_PUBLISH_LIVE_FILE) == 0);
    ordered = true; /* fixture preparation is not controller publication */
    check("LIVE missing state still requires explicit initialisation",
          !open_ctrl(&f, false, 15000) && f.ctrl.fault == NGC_CTRL_RECONCILE && missing(&f));
    ngc_controller_close(&f.ctrl);
    require(open_ctrl(&f, true, 15000));
    check("LIVE cannot initialise during battery operation",
          observe(&f, 0, "OB", "50", 0) == NGC_CTRL_WAIT_STARTUP && missing(&f));
    check("LIVE fresh mains and group zero permit durable bootstrap",
          observe(&f, 1000, "OL", "100", 0) == NGC_CTRL_CHECKPOINTED &&
          stored(&f, 0, false, 0));
    state_committed = false;
    check("LIVE commits durable state before group publication",
          observe(&f, 2000, "OB", "75", 0) == NGC_CTRL_PUBLISHED &&
          state_committed && ordered && stored(&f, 2, true, 0) && file_group(&f, 2));
    check("LIVE old advertised group does not confirm",
          observe(&f, 2001, "OB", "75", 0) == NGC_CTRL_WAIT_READBACK);
    check("LIVE fresh advertised group confirms",
          observe(&f, 2002, "OB", "75", 2) == NGC_CTRL_CONFIRMED);
    ngc_controller_close(&f.ctrl);
    f.config.mode = NGC_MODE_TEST;
    check("LIVE state cannot restore to TEST",
          !open_ctrl(&f, true, 15000) && f.ctrl.fault == NGC_CTRL_STORAGE);
    ngc_controller_close(&f.ctrl);
    f.config.mode = NGC_MODE_LIVE;
    require(open_ctrl(&f, false, 15000));
    check("LIVE restart preserves group without repeat publication",
          observe(&f, 0, "OB", "75", 2) == NGC_CTRL_UNCHANGED &&
          file_group(&f, 2));
    online_until(&f, 1000, 291000, 2);
    check("LIVE reset requires the whole 300-second streak",
          observe(&f, 300999, "OL", "100", 2) == NGC_CTRL_UNCHANGED &&
          file_group(&f, 2));
    state_committed = false;
    check("LIVE reset is durable before publication",
          observe(&f, 301000, "OL", "100", 2) == NGC_CTRL_PUBLISHED &&
          stored(&f, 0, false, 0) && file_group(&f, 0) && ordered && state_committed);
    check("LIVE zero is confirmed by fresh read-back",
          observe(&f, 301001, "OL", "100", 0) == NGC_CTRL_CONFIRMED);
    fixture_destroy(&f);

    fixture_init(&f, 0);
    f.config.mode = NGC_MODE_LIVE;
    require(renameat(f.pub, NGC_PUBLISH_FILE, f.pub, NGC_PUBLISH_LIVE_FILE) == 0);
    ordered = true;
    start_idle(&f);
    fault = STATE_SYNC;
    check("LIVE failed state sync inhibits group publication",
          observe(&f, 1000, "OB", "75", 0) == NGC_CTRL_ERROR &&
          f.ctrl.fault == NGC_CTRL_STORAGE && file_group(&f, 0) &&
          stored(&f, 0, false, 0));
    fault = NONE;
    ngc_controller_close(&f.ctrl);
    require(open_ctrl(&f, false, 15000));
    require(observe(&f, 0, "OL", "100", 0) == NGC_CTRL_UNCHANGED);
    fault = PUBLISH_RENAME;
    check("LIVE failed publish leaves durable candidate without false confirmation",
          observe(&f, 1000, "OB", "75", 0) == NGC_CTRL_ERROR &&
          f.ctrl.fault == NGC_CTRL_PUBLICATION && stored(&f, 2, true, 0) &&
          file_group(&f, 0));
    fault = NONE;
    ngc_controller_close(&f.ctrl);
    check("LIVE mismatch after failed publish refuses automatic replay",
          !open_ctrl(&f, false, 15000) && f.ctrl.fault == NGC_CTRL_RECONCILE &&
          file_group(&f, 0));
    fixture_destroy(&f);

    fixture_init(&f, 0);
    put(f.state, NGC_STORE_RECORD, "corrupt", 0600);
    check("Corrupt state cannot authorise publication",
          !open_ctrl(&f, true, 15000) && f.ctrl.fault == NGC_CTRL_STORAGE && file_group(&f, 0));
    fixture_destroy(&f);

    fixture_init(&f, 0);
    start_idle(&f);
    require(unlinkat(f.pub, NGC_PUBLISH_FILE, 0) == 0);
    char data[256];
    require(ngc_publish_format(0, data, sizeof data));
    put(f.pub, NGC_PUBLISH_FILE, data, 0640);
    check("External file replacement blocks even on an idle sample",
          observe(&f, 1000, "OL", "100", 0) == NGC_CTRL_ERROR &&
          f.ctrl.fault == NGC_CTRL_PUBLICATION);
    fixture_destroy(&f);
    check("All temporary fixtures removed", true);
    printf("\nController summary: %u passed, %u failed\n", passed, failed);
    return failed ? 1 : 0;
}
