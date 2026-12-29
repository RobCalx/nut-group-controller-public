/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef NGC_NUT_H
#define NGC_NUT_H

#include "config.h"
#include <sys/types.h>

/* Observed on a completed, successful read-only connection; never inferred
 * from the configuration or from parsed NUT values alone. */
enum ngc_nut_security {
    NGC_NUT_SECURITY_UNKNOWN, NGC_NUT_SECURITY_PLAIN, NGC_NUT_SECURITY_TLS_VERIFIED
};

static inline bool ngc_nut_security_matches(enum ngc_transport configured,
                                            enum ngc_nut_security measured)
{
    return (configured == NGC_TRANSPORT_PLAIN && measured == NGC_NUT_SECURITY_PLAIN) ||
           (configured == NGC_TRANSPORT_TLS_REQUIRED && measured == NGC_NUT_SECURITY_TLS_VERIFIED);
}

#define NGC_NUT_STATUS_CAPACITY 256u

struct ngc_nut_snapshot {
    struct ngc_sample sample;
    unsigned published_group;
    enum ngc_nut_security security;
    char raw_status[NGC_NUT_STATUS_CAPACITY]; /* exact validated ups.status; diagnostic only */
};

/* Canonical zero-padded printable ASCII with at least one non-space
 * token for a successful observation; otherwise all bytes must be zero. */
static inline bool ngc_nut_raw_status_valid(const char raw[NGC_NUT_STATUS_CAPACITY],
                                            bool present)
{
    bool ended = false, token = false;
    for (size_t i = 0; i < NGC_NUT_STATUS_CAPACITY; ++i) {
        unsigned char c = (unsigned char)raw[i];
        if (c == 0) ended = true;
        else {
            if (!present || ended || c < 32 || c > 126) return false;
            if (c != ' ') token = true;
        }
    }
    return ended && token == present;
}

bool ngc_nut_raw_status_matches(const char raw[NGC_NUT_STATUS_CAPACITY],
                                bool ignore_off_status, enum ngc_power expected);

/* The voltage is a separate, diagnostic-only observation. Preserve the
 * exact bounded decimal representation, never convert charge into volts. */
#define NGC_NUT_VOLTAGE_CAPACITY 32u
struct ngc_nut_voltage {
    enum ngc_nut_security security;
    char value[NGC_NUT_VOLTAGE_CAPACITY];
};
bool ngc_nut_voltage_valid(const char value[NGC_NUT_VOLTAGE_CAPACITY]);

static inline bool ngc_nut_voltage_consistent(const struct ngc_nut_voltage *v,
                                              enum ngc_transport transport)
{
    if (v->security != NGC_NUT_SECURITY_UNKNOWN)
        return ngc_nut_security_matches(transport, v->security) &&
               ngc_nut_voltage_valid(v->value);
    for (size_t i = 0; i < sizeof v->value; ++i)
        if (v->value[i] != 0) return false;
    return true;
}

enum ngc_nut_result {
    NGC_NUT_PENDING, NGC_NUT_OK, NGC_NUT_ERROR, NGC_NUT_TIMEOUT
};

/* An unknown power status is a valid observation of uncertainty.
 * Invalid/missing charge is not zero charge. Invalid control group
 * rejects the complete snapshot. Input strings must be NUL terminated. */
bool ngc_nut_parse(const char *status, const char *charge, const char *group,
                   struct ngc_nut_snapshot *out);

/* Explicit opt-in ignores only the OFF token, not ambiguity or FSD.
 * The default parser above retains strict v1.0 behaviour. */
bool ngc_nut_parse_with_policy(const char *status, const char *charge,
                               const char *group, bool ignore_off_status,
                               struct ngc_nut_snapshot *out);

/* One-shot isolated read process. Run under the service identity. Single-threaded caller owns child
 * reaping and must not initialise libupsclient in the parent. Standard
 * descriptors must be safe. Treat handle fields as private. */
struct ngc_nut_reader {
    pid_t pid;
    int fd;
    uint64_t deadline_ms;
    enum ngc_transport expected_transport;
    bool ignore_off_status;
    bool voltage_only;
};

#define NGC_NUT_READER_INITIALIZER { .fd = -1 }

/* Local backend capability only; no network or certificate verification. */
bool ngc_nut_transport_available(enum ngc_transport transport);

/* Start from validated config. Never contacts NUT in the parent. */
bool ngc_nut_start(struct ngc_nut_reader *reader, const struct ngc_config *config);
/* Nonblocking; only OK publishes a snapshot. All other results clear out.
 * A complete packet is accepted once, strictly before the query deadline.
 * Caller must poll regularly and use UNKNOWN for unavailable observations. */
enum ngc_nut_result ngc_nut_poll(struct ngc_nut_reader *reader,
                                 struct ngc_nut_snapshot *out);
/* Separate connection, exactly one physical battery.voltage GET. Same
 * deadline and transport verification as the mandatory worker. Non-OK
 * clears the voltage output; neither API accepts the other's handle.
 * This primitive never feeds the controller observation. */
bool ngc_nut_voltage_start(struct ngc_nut_reader *reader, const struct ngc_config *config);
enum ngc_nut_result ngc_nut_voltage_poll(struct ngc_nut_reader *reader,
                                         struct ngc_nut_voltage *out);
/* Cancel without waiting. Poll or cancel must precede reaping. */
void ngc_nut_cancel(struct ngc_nut_reader *reader);
/* 1 reaped/idle, 0 still running, -1 error. Never waits for a child.
 * No replacement may start until the previous child is reaped. */
int ngc_nut_reap(struct ngc_nut_reader *reader);

#endif
