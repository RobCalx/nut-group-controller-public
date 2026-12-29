/* SPDX-License-Identifier: GPL-2.0-or-later */
#define _GNU_SOURCE
#include "nut.h"
#include "monotonic.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <string.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "nut_transport.h"
#include "startup.h"

enum { RAW_OFFSET = 7, PACKET = RAW_OFFSET + NGC_NUT_STATUS_CAPACITY,
       VOLTAGE_PACKET = 2 + NGC_NUT_VOLTAGE_CAPACITY };
_Static_assert(PACKET <= PIPE_BUF && VOLTAGE_PACKET <= PIPE_BUF, "atomic worker packets");
enum variable_result { VAR_ERROR, VAR_OK, VAR_ABSENT };

static enum variable_result get(UPSCONN_t *conn, const char *ups,
                                const char *var, char *out, size_t capacity)
{
    const char *q[] = {"VAR", ups, var};
    size_t count = 0;
    char **a = NULL;
    if (upscli_get(conn, 3, q, &count, &a) != 0) {
        int error = upscli_upserror(conn);
        return (error == UPSCLI_ERR_VARNOTSUPP || error == UPSCLI_ERR_VARUNKNOWN ||
                error == UPSCLI_ERR_UNKNOWNVAR) ? VAR_ABSENT : VAR_ERROR;
    }
    if (a == NULL || count != 4 || a[0] == NULL || a[1] == NULL ||
        a[2] == NULL || a[3] == NULL || strcmp(a[0], q[0]) ||
        strcmp(a[1], ups) || strcmp(a[2], var))
        return VAR_ERROR;
    size_t n = strlen(a[3]);
    if (n >= capacity)
        return VAR_ERROR;
    memcpy(out, a[3], n + 1);
    return VAR_OK;
}

static bool connect_nut(const struct ngc_config *c, UPSCONN_t *conn)
{
    struct timeval limit = { .tv_sec = (time_t)c->connect_timeout_s };
    const bool tls = c->transport == NGC_TRANSPORT_TLS_REQUIRED;
    char sql_path[4u + NGC_CERTPATH_MAX + 1u];
    if (tls) {
        /* Validate inside the deadline-bounded worker before contacting
         * NUT, then explicitly select the reviewed NSS SQL format. */
        if (!ngc_tls_trust_valid(c)) return false;
        memcpy(sql_path, "sql:", 4);
        memcpy(sql_path + 4, c->certpath, strlen(c->certpath) + 1u);
    }
    return ngc_nut_connect(conn, c->server, (uint16_t)c->port, &limit,
                           tls, tls ? sql_path : NULL) == NGC_NUT_CONNECT_OK;
}

static bool query(const struct ngc_config *c, struct ngc_nut_snapshot *s)
{
    UPSCONN_t conn = {0};
    char status[NGC_NUT_STATUS_CAPACITY], charge[64] = {0}, group[64];
    const bool tls = c->transport == NGC_TRANSPORT_TLS_REQUIRED;
    if (!connect_nut(c, &conn)) return false;
    bool ok = false;
    if (get(&conn, c->physical_ups, "ups.status", status, sizeof status) == VAR_OK) {
        enum variable_result r = get(&conn, c->physical_ups, "battery.charge",
                                     charge, sizeof charge);
        if (r != VAR_ERROR &&
            get(&conn, c->control_ups, "shutdown.group", group, sizeof group) == VAR_OK)
            ok = ngc_nut_parse_with_policy(status, charge, group, c->ignore_off_status, s);
    }
    /* The adapter already required the verified TLS handshake (or
     * deliberate plaintext). Check the actual session after the GETs,
     * before disconnect, and publish evidence only after clean teardown. */
    int ssl = ok ? upscli_ssl(&conn) : -1;
    bool disconnected = ngc_nut_disconnect(&conn);
    if (!ok || !disconnected || ssl != (tls ? 1 : 0)) return false;
    s->security = ssl == 1 ? NGC_NUT_SECURITY_TLS_VERIFIED : NGC_NUT_SECURITY_PLAIN;
    return true;
}

static bool query_voltage(const struct ngc_config *c, struct ngc_nut_voltage *v)
{
    UPSCONN_t conn = {0};
    if (!connect_nut(c, &conn)) return false;
    bool ok = get(&conn, c->physical_ups, "battery.voltage", v->value,
                  sizeof v->value) == VAR_OK && ngc_nut_voltage_valid(v->value);
    int ssl = ok ? upscli_ssl(&conn) : -1;
    bool disconnected = ngc_nut_disconnect(&conn);
    if (!ok || !disconnected || ssl != (c->transport == NGC_TRANSPORT_TLS_REQUIRED ? 1 : 0))
        return false;
    v->security = ssl == 1 ? NGC_NUT_SECURITY_TLS_VERIFIED : NGC_NUT_SECURITY_PLAIN;
    return true;
}

static bool name(const char *p, size_t capacity, bool host)
{
    const char *end = memchr(p, 0, capacity);
    if (end == NULL || end == p)
        return false;
    for (; p < end; ++p) {
        char c = *p;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-' ||
              (host && (c == ':' || c == '%'))))
            return false;
    }
    return true;
}

bool ngc_nut_transport_available(enum ngc_transport transport)
{
    return transport == NGC_TRANSPORT_PLAIN ||
           (transport == NGC_TRANSPORT_TLS_REQUIRED && ngc_nut_tls_supported());
}

static bool config_ok(const struct ngc_config *c)
{
    return c != NULL && (c->mode == NGC_MODE_TEST || c->mode == NGC_MODE_LIVE) &&
           ngc_config_transport_valid(c) &&
           ngc_nut_transport_available(c->transport) &&
           c->port > 0 && c->port <= 65535 &&
           c->connect_timeout_s > 0 && c->connect_timeout_s <= 86400 &&
           c->query_timeout_s > 0 && c->query_timeout_s <= 86400 &&
           name(c->server, sizeof c->server, true) &&
           name(c->physical_ups, sizeof c->physical_ups, false) &&
           name(c->control_ups, sizeof c->control_ups, false) &&
           strcmp(c->physical_ups, c->control_ups) != 0;
}

static void child(int fd, const struct ngc_config *c, bool voltage_only)
{
    /* Do not retain state locks, sockets or unrelated IPC. Linux >= 5.9. */
    if ((fd > 3 && close_range(3u, (unsigned)fd - 1u, 0) != 0) ||
        close_range((unsigned)fd + 1u, UINT_MAX, 0) != 0)
        _exit(1);
    /* Library diagnostics (including SSL startup chatter) are not
     * service messages. Parent interprets only the validated result. */
    int nullfd = open("/dev/null", O_WRONLY | O_CLOEXEC | O_NOFOLLOW);
    if (nullfd < 0 || dup2(nullfd, STDOUT_FILENO) < 0 ||
        dup2(nullfd, STDERR_FILENO) < 0) _exit(1);
    if (nullfd > STDERR_FILENO) close(nullfd);
    if (voltage_only) {
        struct ngc_nut_voltage v = {0};
        unsigned char b[VOLTAGE_PACKET] = {0};
        if (query_voltage(c, &v)) {
            b[0] = 1;
            b[1] = (unsigned char)v.security;
            memcpy(b + 2, v.value, sizeof v.value);
        }
        ssize_t n;
        do { n = write(fd, b, sizeof b); } while (n < 0 && errno == EINTR);
        _exit(n == (ssize_t)sizeof b ? 0 : 1);
    }
    struct ngc_nut_snapshot s = {0};
    unsigned char b[PACKET] = {0};
    if (query(c, &s)) {
        b[0] = 1;
        b[1] = (unsigned char)s.sample.power;
        b[2] = s.sample.charge_valid ? 1u : 0u;
        b[3] = (unsigned char)(s.sample.charge_centi >> 8);
        b[4] = (unsigned char)s.sample.charge_centi;
        b[5] = (unsigned char)s.published_group;
        b[6] = (unsigned char)s.security;
        memcpy(b + RAW_OFFSET, s.raw_status, sizeof s.raw_status);
    }
    ssize_t n;
    do { n = write(fd, b, sizeof b); } while (n < 0 && errno == EINTR);
    _exit(n == (ssize_t)sizeof b ? 0 : 1);
}

static bool start(struct ngc_nut_reader *r, const struct ngc_config *c, bool voltage_only)
{
    uint64_t now;
    if (r == NULL || r->pid != 0 || r->fd != -1 || !config_ok(c) ||
        !ngc_monotonic_ms(&now) || now > UINT64_MAX - (uint64_t)c->query_timeout_s * 1000u)
        return false;
    int fds[2];
    if (pipe2(fds, O_CLOEXEC | O_NONBLOCK) != 0)
        return false;
    /* Preserve standard descriptors as promised by the API. */
    if (fds[0] < 3 || fds[1] < 3) {
        close(fds[0]); close(fds[1]);
        return false;
    }
    pid_t pid = fork();
    if (pid == 0) {
        close(fds[0]);
        child(fds[1], c, voltage_only);
    }
    close(fds[1]);
    if (pid < 0) {
        close(fds[0]);
        return false;
    }
    r->pid = pid;
    r->fd = fds[0];
    r->deadline_ms = now + (uint64_t)c->query_timeout_s * 1000u;
    r->expected_transport = c->transport;
    r->ignore_off_status = c->ignore_off_status;
    r->voltage_only = voltage_only;
    return true;
}

bool ngc_nut_start(struct ngc_nut_reader *r, const struct ngc_config *c)
{
    return start(r, c, false);
}

bool ngc_nut_voltage_start(struct ngc_nut_reader *r, const struct ngc_config *c)
{
    return start(r, c, true);
}

void ngc_nut_cancel(struct ngc_nut_reader *r)
{
    if (r == NULL)
        return;
    if (r->fd >= 0) { close(r->fd); r->fd = -1; }
    if (r->pid > 0) (void)kill(r->pid, SIGKILL);
}

int ngc_nut_reap(struct ngc_nut_reader *r)
{
    if (r == NULL || r->fd >= 0)
        return -1;
    if (r->pid == 0)
        return 1;
    pid_t p = waitpid(r->pid, NULL, WNOHANG);
    if (p == 0 || (p < 0 && errno == EINTR))
        return 0;
    if (p < 0) {
        if (errno == ECHILD)
            *r = (struct ngc_nut_reader)NGC_NUT_READER_INITIALIZER;
        return -1;
    }
    *r = (struct ngc_nut_reader)NGC_NUT_READER_INITIALIZER;
    return 1;
}

/* A complete packet is consumed at most once and strictly before the
 * deadline. The caller validates its own packet type before publication. */
static enum ngc_nut_result read_packet(struct ngc_nut_reader *r,
                                       unsigned char *b, size_t size)
{
    uint64_t now;
    if (!ngc_monotonic_ms(&now)) {
        ngc_nut_cancel(r);
        return NGC_NUT_ERROR;
    }
    if (now >= r->deadline_ms) {
        ngc_nut_cancel(r);
        return NGC_NUT_TIMEOUT;
    }
    ssize_t n = read(r->fd, b, size);
    if (n < 0 && (errno == EAGAIN || errno == EINTR))
        return NGC_NUT_PENDING;
    if (!ngc_monotonic_ms(&now)) {
        ngc_nut_cancel(r);
        return NGC_NUT_ERROR;
    }
    if (now >= r->deadline_ms) {
        ngc_nut_cancel(r);
        return NGC_NUT_TIMEOUT;
    }
    if (n != (ssize_t)size || b[0] != 1) {
        ngc_nut_cancel(r);
        return NGC_NUT_ERROR;
    }
    return NGC_NUT_OK;
}

enum ngc_nut_result ngc_nut_poll(struct ngc_nut_reader *r,
                                 struct ngc_nut_snapshot *out)
{
    if (out != NULL) *out = (struct ngc_nut_snapshot){0};
    if (r == NULL || r->pid <= 0 || r->fd < 0 || out == NULL || r->voltage_only)
        return NGC_NUT_ERROR;
    unsigned char b[PACKET];
    enum ngc_nut_result result = read_packet(r, b, sizeof b);
    if (result != NGC_NUT_OK) return result;
    if (b[1] > NGC_POWER_BATTERY || b[2] > 1 ||
        !ngc_nut_security_matches(r->expected_transport, (enum ngc_nut_security)b[6])) {
        ngc_nut_cancel(r);
        return NGC_NUT_ERROR;
    }
    unsigned charge = ((unsigned)b[3] << 8) | b[4];
    if (charge > NGC_CHARGE_FULL || (!b[2] && charge != 0) ||
        !ngc_nut_raw_status_matches((const char *)b + RAW_OFFSET, r->ignore_off_status,
                                    (enum ngc_power)b[1])) {
        ngc_nut_cancel(r);
        return NGC_NUT_ERROR;
    }
    close(r->fd);
    r->fd = -1;
    *out = (struct ngc_nut_snapshot){
        .sample = { .power = (enum ngc_power)b[1], .charge_valid = b[2] != 0,
                    .charge_centi = charge },
        .published_group = b[5],
        .security = (enum ngc_nut_security)b[6]
    };
    memcpy(out->raw_status, b + RAW_OFFSET, sizeof out->raw_status);
    return NGC_NUT_OK;
}


enum ngc_nut_result ngc_nut_voltage_poll(struct ngc_nut_reader *r,
                                         struct ngc_nut_voltage *out)
{
    if (out != NULL) *out = (struct ngc_nut_voltage){0};
    if (r == NULL || r->pid <= 0 || r->fd < 0 || out == NULL || !r->voltage_only)
        return NGC_NUT_ERROR;
    unsigned char b[VOLTAGE_PACKET];
    enum ngc_nut_result result = read_packet(r, b, sizeof b);
    if (result != NGC_NUT_OK) return result;
    enum ngc_nut_security security = (enum ngc_nut_security)b[1];
    if (!ngc_nut_security_matches(r->expected_transport, security) ||
        !ngc_nut_voltage_valid((const char *)b + 2)) {
        ngc_nut_cancel(r);
        return NGC_NUT_ERROR;
    }
    close(r->fd);
    r->fd = -1;
    out->security = security;
    memcpy(out->value, b + 2, sizeof out->value);
    return NGC_NUT_OK;
}
