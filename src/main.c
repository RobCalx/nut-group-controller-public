/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include "runtime.h"
#include "startup.h"
#include "log.h"
#include "status_file.h"
#include "status_format.h"
#include "status_process.h"
#include "monotonic.h"
#include <pwd.h>
#include <signal.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifndef NGC_VERSION
#define NGC_VERSION "1.1"
#endif
#define DEFAULT_CONFIG "/etc/nut/nut-group-controller.conf"
#define TEST_STATUS "/run/nut-group-controller-test"
#define LIVE_STATUS "/run/nut-group-controller-live"

static volatile sig_atomic_t stopping;
static void request_stop(int sig) { (void)sig; stopping = 1; }

static bool signals(void)
{
    struct sigaction action = { .sa_handler = request_stop };
    struct sigaction child = { .sa_handler = SIG_DFL };
    sigset_t set;
    return sigemptyset(&action.sa_mask) == 0 && sigemptyset(&child.sa_mask) == 0 &&
           sigaction(SIGTERM, &action, NULL) == 0 &&
           sigaction(SIGINT, &action, NULL) == 0 &&
           sigaction(SIGCHLD, &child, NULL) == 0 &&
           signal(SIGPIPE, SIG_IGN) != SIG_ERR &&
           sigemptyset(&set) == 0 && sigaddset(&set, SIGTERM) == 0 &&
           sigaddset(&set, SIGINT) == 0 && sigprocmask(SIG_UNBLOCK, &set, NULL) == 0;
}

static void pause_step(void)
{
    struct timespec delay = { .tv_nsec = 20000000 };
    (void)nanosleep(&delay, NULL);
}

static bool shutdown_runtime(struct ngc_runtime *r)
{
    struct ngc_runtime_report report;
    struct timespec start, now;
    ngc_runtime_stop(r);
    if (clock_gettime(CLOCK_MONOTONIC, &start) != 0) return false;
    for (;;) {
        enum ngc_runtime_result result = ngc_runtime_step(r, &report);
        if (result == NGC_RUNTIME_STOPPED) return ngc_runtime_close(r);
        if (result == NGC_RUNTIME_FAILED) {
            (void)ngc_runtime_close(r);
            return false;
        }
        if (clock_gettime(CLOCK_MONOTONIC, &now) != 0 ||
            now.tv_sec - start.tv_sec >= 6) return false;
        pause_step();
    }
}

static void help(void)
{
    puts("NUT Group Controller " NGC_VERSION "\n"
         "Usage: nut-group-controller OPTION\n\n"
         "  --help, -h\n  --version, -V\n"
         "  --check-config [--config ABSOLUTE_PATH]\n"
         "  --check-idle-state --config ABSOLUTE_PATH --state-dir ABSOLUTE_PATH\n"
         "  --status [--config ABSOLUTE_PATH] [--status-dir ABSOLUTE_PATH]\n"
         "  --run-test --config ABSOLUTE_PATH --state-dir ABSOLUTE_PATH\n"
         "             --publish-dir ABSOLUTE_PATH [--initialise] [--status-dir ABSOLUTE_PATH]\n"
         "  --run-live --config ABSOLUTE_PATH --state-dir ABSOLUTE_PATH\n"
         "             --publish-dir ABSOLUTE_PATH [--initialise] [--status-dir ABSOLUTE_PATH]\n\n"
         "Default check configuration: " DEFAULT_CONFIG "\n"
         "Status directories: " TEST_STATUS " or " LIVE_STATUS "\n"
         "Foreground status publishing is optional; read-only status needs a live matching instance.\n"
         "Both modes require an unprivileged user and existing private directories.\n"
         "TEST publishes control.test.dev; LIVE publishes control.dev.\n"
         "LIVE requires sibling live/state and live/publish directories.\n"
         "--initialise permits missing state\n"
         "only after fresh online group-zero reconciliation. LIVE can affect clients.\n"
         "Exit codes: 0 success, 1 operational failure, 2 invalid arguments.");
}

static int usage_error(void)
{
    fputs("Invalid arguments; use --help.\n", stderr);
    return 2;
}

static bool absolute(const char *p)
{ return p && p[0] == '/' && p[1] && p[1] != '/'; }

static bool suffix(const char *path, const char *end)
{
    size_t n = strlen(path), e = strlen(end);
    return n >= e && strcmp(path + n - e, end) == 0;
}

/* Preserve the existing TEST fixture interface, but reserve the canonical
 * LIVE layout. LIVE requires both paths below the same live directory. */
static bool mode_paths(enum ngc_mode mode, const char *state, const char *pub)
{
    bool live_state = suffix(state, "/live/state");
    bool live_pub = suffix(pub, "/live/publish");
    if (mode == NGC_MODE_TEST)
        return !live_state && !live_pub &&
               !suffix(state, "/live/publish") && !suffix(pub, "/live/state");
    if (mode != NGC_MODE_LIVE || !live_state || !live_pub) return false;
    size_t a = strlen(state) - strlen("/state");
    size_t b = strlen(pub) - strlen("/publish");
    return a == b && memcmp(state, pub, a) == 0;
}

static bool status_path(enum ngc_mode mode, const char *path)
{
    return suffix(path, mode == NGC_MODE_TEST ?
                  "/nut-group-controller-test" : "/nut-group-controller-live");
}

static bool within(const char *path, const char *parent)
{
    size_t n = strlen(parent);
    return strncmp(path, parent, n) == 0 && (path[n] == '/' || path[n] == '\0');
}

/* Diagnostic publication is optional and never affects runtime outcomes.
 * Report only a failure transition, and retry on the next heartbeat. */
static void publish_status(int dir, const struct ngc_config *cfg,
                           const struct ngc_runtime *r, struct ngc_status_record *record,
                           struct ngc_log *log, bool *warned)
{
    if (dir < 0) return;
    bool ok = ngc_monotonic_ms(&record->captured_ms) &&
              ngc_runtime_inspect(r, record->captured_ms, &record->status) &&
              ngc_status_file_publish(dir, cfg, record);
    if (!ok && !*warned)
        ngc_log_message(log, NGC_PRIO_WARNING, "status snapshot unavailable");
    if (ok && *warned)
        ngc_log_message(log, NGC_PRIO_NOTICE, "status snapshot recovered");
    *warned = !ok;
}

static int show_status(const struct ngc_config *cfg, const char *path)
{
    uid_t owner = geteuid();
    gid_t group = getegid();
    if (owner == 0) {
        const struct passwd *account = getpwnam("ngc");
        if (!account || account->pw_uid == 0) {
            fputs("Status unavailable: service identity not installed.\n", stderr);
            return 1;
        }
        owner = account->pw_uid;
        group = account->pw_gid;
    }
    int dir = ngc_open_private_directory(path, owner, group);
    if (dir < 0) {
        fputs("Status unavailable: private status directory unavailable or unsafe.\n", stderr);
        return 1;
    }
    struct ngc_status_record r;
    uint64_t now;
    enum ngc_status_file_result result = NGC_STATUS_FILE_INVALID;
    /* A replacement may be captured just after the reader's clock
     * sample. Retry once with a fresh clock, never extrapolate. */
    for (unsigned i = 0; i < 2; ++i) {
        if (!ngc_monotonic_ms(&now)) break;
        result = ngc_status_file_read(dir, owner, group, cfg, now, &r);
        if (result != NGC_STATUS_FILE_INVALID) break;
    }
    close(dir);
    if (result != NGC_STATUS_FILE_OK) {
        const char *reason = result == NGC_STATUS_FILE_STALE ? "snapshot expired" :
            result == NGC_STATUS_FILE_MISMATCH ? "configuration mismatch" :
            result == NGC_STATUS_FILE_UNAVAILABLE ? "no snapshot" : "invalid snapshot";
        fprintf(stderr, "Status unavailable: %s.\n", reason);
        return 1;
    }
    uint64_t ticks;
    if (!ngc_status_process(r.pid, owner, group, &ticks) || ticks != r.start_ticks) {
        fputs("Status unavailable: source process is no longer verifiable.\n", stderr);
        return 1;
    }
    struct timespec wall;
    uint64_t utc_now_s = 0; /* unavailable wall clock does not affect status */
    if (clock_gettime(CLOCK_REALTIME, &wall) == 0 && wall.tv_sec > 0 &&
        (uint64_t)wall.tv_sec <= NGC_EVENT_UTC_MAX)
        utc_now_s = (uint64_t)wall.tv_sec;
    char text[NGC_STATUS_TEXT_MAX];
    if (!ngc_status_format(&r.status, cfg->mode, cfg->transport, &cfg->policy,
                           utc_now_s, text, sizeof text)) {
        fputs("Status unavailable: invalid diagnostic data.\n", stderr);
        return 1;
    }
    if (fputs(text, stdout) == EOF ||
        printf("Snapshot age: %llu ms\n", (unsigned long long)(now - r.captured_ms)) < 0 ||
        fflush(stdout) == EOF)
        return 1;
    return r.status.running ? 0 : 1;
}

static const char *transport_error(const struct ngc_config *cfg)
{
    if (!ngc_nut_transport_available(cfg->transport))
        return "TLS backend unavailable or unqualified";
    if (cfg->transport == NGC_TRANSPORT_TLS_REQUIRED) {
        if (geteuid() == 0 || getuid() != geteuid() || getgid() != getegid())
            return "TLS trust check requires the unprivileged service identity";
        if (!ngc_tls_trust_valid(cfg))
            return "TLS trust directory unavailable, unsafe or writable";
    }
    return NULL;
}

static int check_idle_state(const struct ngc_config *cfg, const char *path)
{
    if (geteuid() == 0 || getuid() != geteuid() || getgid() != getegid() ||
        (cfg->mode == NGC_MODE_LIVE && !suffix(path, "/live/state")) ||
        (cfg->mode == NGC_MODE_TEST &&
         (suffix(path, "/live/state") || suffix(path, "/live/publish")))) {
        fputs("Idle state check requires the matching unprivileged service identity and state path.\n", stderr);
        return 1;
    }
    int fd = ngc_open_private_directory(path, geteuid(), getegid());
    bool ok = fd >= 0 && ngc_store_check_idle(fd, cfg);
    if (fd >= 0) close(fd);
    if (!ok) {
        fputs("Idle state not confirmed (busy, missing, unsafe, mismatched or active state).\n", stderr);
        return 1;
    }
    puts("Persisted event: idle, group 0. No NUT or publication verification.");
    return 0;
}

static int run(const struct ngc_config *cfg, enum ngc_mode requested, const char *state_path,
               const char *pub_path, const char *status_dir, bool initialise)
{
    struct ngc_log log;
    enum ngc_mode log_mode = requested;
    if (!ngc_log_init(&log, cfg, ngc_log_stderr, &log_mode)) return 1;
    if (cfg->mode != requested || !mode_paths(requested, state_path, pub_path) ||
        getuid() == 0 || geteuid() != getuid() ||
        getegid() != getgid()) {
        ngc_log_message(&log, NGC_PRIO_ERROR, "Start requires matching mode, mode-specific paths and a non-root identity.");
        return 1;
    }
    const char *error = transport_error(cfg);
    if (error) {
        ngc_log_message(&log, NGC_PRIO_ERROR, "%s", error);
        return 1;
    }
    for (int fd = 0; fd < 3; ++fd) {
        if (fcntl(fd, F_GETFD) < 0) {
            ngc_log_message(&log, NGC_PRIO_ERROR, "Standard descriptor unavailable.");
            return 1;
        }
    }
    if (!signals()) { ngc_log_message(&log, NGC_PRIO_ERROR, "Signal setup failed."); return 1; }
    umask(0077);
    int state = ngc_open_directory(state_path);
    int pub = ngc_open_directory(pub_path);
    struct stat s, p;
    bool valid = state >= 0 && pub >= 0 && fstat(state, &s) == 0 &&
                 fstat(pub, &p) == 0 &&
                 (s.st_dev != p.st_dev || s.st_ino != p.st_ino) &&
                 s.st_uid == geteuid() && s.st_gid == getegid() &&
                 (s.st_mode & 07777) == 0700 &&
                 p.st_uid == geteuid() && (p.st_mode & 07777) == 02750;
    struct ngc_runtime r = NGC_RUNTIME_INITIALIZER;
    bool opened = valid && !stopping &&
                  ngc_runtime_open(&r, cfg, state, pub, p.st_gid, initialise);
    int diag_dir = -1;
    if (opened && status_dir) {
        /* Never publish status into either durable domain, even if an
         * administrator supplied an incorrect path or bind alias. */
        struct stat d;
        if (!within(status_dir, state_path) && !within(status_dir, pub_path) &&
            !within(state_path, status_dir) && !within(pub_path, status_dir))
            diag_dir = ngc_open_private_directory(status_dir, geteuid(), getegid());
        if (diag_dir >= 0 && (fstat(diag_dir, &d) != 0 ||
            (d.st_dev == s.st_dev && d.st_ino == s.st_ino) ||
            (d.st_dev == p.st_dev && d.st_ino == p.st_ino))) {
            close(diag_dir);
            diag_dir = -1;
        }
    }
    if (state >= 0) close(state);
    if (pub >= 0) close(pub);
    if (!opened) {
        ngc_log_message(&log, NGC_PRIO_ERROR,
                        "startup refused (directory, lock, state or publication; fault=%s)",
                        ngc_log_fault(r.controller.fault));
        (void)ngc_runtime_close(&r);
        return 1;
    }
    if (cfg->ignore_off_status)
        ngc_log_message(&log, NGC_PRIO_WARNING, "IGNORE_OFF_STATUS=YES; OFF status token is ignored for power classification");
    ngc_log_message(&log, NGC_PRIO_INFO, "foreground controller started");
    struct ngc_status_record diagnostic = { .pid = (uint64_t)getpid() };
    if (diag_dir >= 0 &&
        !ngc_status_process(diagnostic.pid, geteuid(), getegid(), &diagnostic.start_ticks)) {
        close(diag_dir);
        diag_dir = -1;
    }
    if (status_dir && diag_dir < 0)
        ngc_log_message(&log, NGC_PRIO_WARNING, "status directory or process identity unavailable");
    if (diag_dir >= 0) ngc_runtime_enable_voltage(&r);
    bool status_warned = false;
    publish_status(diag_dir, cfg, &r, &diagnostic, &log, &status_warned);
    uint64_t last_status = diagnostic.captured_ms;
    bool failed = false;
    while (!stopping) {
        struct ngc_runtime_report report;
        enum ngc_runtime_result result = ngc_runtime_step(&r, &report);
        if (result == NGC_RUNTIME_FAILED) {
            publish_status(diag_dir, cfg, &r, &diagnostic, &log, &status_warned);
            ngc_log_message(&log, NGC_PRIO_ERROR, "controller blocked; fault=%s",
                            ngc_log_fault(r.controller.fault));
            failed = true;
            break;
        }
        if (result == NGC_RUNTIME_OBSERVED)
            ngc_log_observe(&log, r.controller.last_ms, &report, &r.controller);
        /* Publish after each completed query and at most one periodic
         * heartbeat per second; pending queries are not observations. */
        if (diag_dir >= 0 && (result == NGC_RUNTIME_OBSERVED ||
            (r.controller.last_ms >= last_status &&
             r.controller.last_ms - last_status >= 1000u))) {
            publish_status(diag_dir, cfg, &r, &diagnostic, &log, &status_warned);
            last_status = diagnostic.captured_ms;
        }
        if (!stopping) pause_step();
    }
    ngc_runtime_stop(&r);
    publish_status(diag_dir, cfg, &r, &diagnostic, &log, &status_warned);
    if (diag_dir >= 0) close(diag_dir);
    bool clean = shutdown_runtime(&r);
    ngc_log_message(&log, clean ? NGC_PRIO_INFO : NGC_PRIO_ERROR,
                    "%s", clean ? "foreground controller stopped" : "child cleanup incomplete");
    return failed || !clean ? 1 : 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h"))) {
        help(); return 0;
    }
    if (argc == 2 && (!strcmp(argv[1], "--version") || !strcmp(argv[1], "-V"))) {
        puts("nut-group-controller " NGC_VERSION); return 0;
    }
    if (argc < 2) return usage_error();
    bool check = !strcmp(argv[1], "--check-config");
    bool status = !strcmp(argv[1], "--status");
    bool idle = !strcmp(argv[1], "--check-idle-state");
    bool test = !strcmp(argv[1], "--run-test");
    bool live = !strcmp(argv[1], "--run-live");
    bool start = test || live;
    if (!check && !start && !status && !idle) return usage_error();
    const char *config = NULL, *state = NULL, *pub = NULL, *status_dir = NULL;
    bool initialise = false;
    for (int i = 2; i < argc; ++i) {
        const char **dest = NULL;
        if (!strcmp(argv[i], "--config")) dest = &config;
        else if ((start || idle) && !strcmp(argv[i], "--state-dir")) dest = &state;
        else if (start && !strcmp(argv[i], "--publish-dir")) dest = &pub;
        else if ((start || status) && !strcmp(argv[i], "--status-dir")) dest = &status_dir;
        else if (start && !initialise && !strcmp(argv[i], "--initialise")) {
            initialise = true; continue;
        } else return usage_error();
        if (*dest || i + 1 >= argc || !absolute(argv[i + 1])) return usage_error();
        *dest = argv[++i];
    }
    if ((start && (!config || !state || !pub)) || (idle && (!config || !state))) return usage_error();
    struct ngc_config c;
    struct ngc_config_diagnostic diag;
    if (!ngc_load_config(config ? config : DEFAULT_CONFIG, &c, &diag)) {
        if (diag.code != NGC_CONFIG_OK)
            fprintf(stderr, "Configuration rejected: %s (line %zu)\n",
                    ngc_config_error_name(diag.code), diag.line);
        else fputs("Configuration unavailable or unsafe.\n", stderr);
        return 1;
    }
    if (idle) return check_idle_state(&c, state);
    if (check) {
        const char *error = transport_error(&c);
        if (error) {
            fprintf(stderr, "Configuration rejected: %s\n", error);
            return 1;
        }
        printf("Configuration: OK | server=%s | port=%u | ups=%s | control=%s | mode=%s | transport=%s | ignore_off_status=%s | groups=%zu | interval=%us | reset=%llus\n",
               c.server, c.port, c.physical_ups, c.control_ups,
               c.mode == NGC_MODE_TEST ? "TEST" : "LIVE",
               c.transport == NGC_TRANSPORT_TLS_REQUIRED ? "TLS_REQUIRED" : "PLAIN",
               c.ignore_off_status ? "YES" : "NO", c.policy.count,
               c.interval_s, (unsigned long long)(c.policy.reset_ms / 1000u));
        if (c.transport == NGC_TRANSPORT_TLS_REQUIRED)
            puts("TLS preflight: backend and trust metadata accepted; peer not contacted or verified.");
        return 0;
    }
    if (status_dir && !status_path(c.mode, status_dir)) return usage_error();
    if (status)
        return show_status(&c, status_dir ? status_dir :
                           c.mode == NGC_MODE_TEST ? TEST_STATUS : LIVE_STATUS);
    return run(&c, live ? NGC_MODE_LIVE : NGC_MODE_TEST, state, pub, status_dir, initialise);
}
