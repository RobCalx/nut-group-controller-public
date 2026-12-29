/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef NGC_CONFIG_H
#define NGC_CONFIG_H

#include "group.h"

#define NGC_CONFIG_MAX_BYTES 65536u
#define NGC_CONFIG_MAX_LINE 512u
#define NGC_HOST_MAX 255u
#define NGC_DEVICE_MAX 127u
#define NGC_CERTPATH_MAX 255u

enum ngc_mode { NGC_MODE_TEST, NGC_MODE_LIVE };
enum ngc_transport { NGC_TRANSPORT_PLAIN, NGC_TRANSPORT_TLS_REQUIRED };
enum ngc_log_level { NGC_LOG_ERROR, NGC_LOG_WARNING, NGC_LOG_INFO, NGC_LOG_DEBUG };

struct ngc_config {
    char server[NGC_HOST_MAX + 1u];
    char certpath[NGC_CERTPATH_MAX + 1u];
    char physical_ups[NGC_DEVICE_MAX + 1u];
    char control_ups[NGC_DEVICE_MAX + 1u];
    unsigned port;
    unsigned interval_s;
    unsigned connect_timeout_s;
    unsigned query_timeout_s;
    unsigned log_repeat_s;
    bool ignore_off_status;
    enum ngc_mode mode;
    enum ngc_transport transport;
    enum ngc_log_level log_level;
    struct ngc_policy policy;
};

enum ngc_config_error {
    NGC_CONFIG_OK = 0,
    NGC_CONFIG_ARGUMENT,
    NGC_CONFIG_LIMIT,
    NGC_CONFIG_SYNTAX,
    NGC_CONFIG_UNKNOWN,
    NGC_CONFIG_DUPLICATE,
    NGC_CONFIG_VALUE,
    NGC_CONFIG_REQUIRED,
    NGC_CONFIG_POLICY,
    NGC_CONFIG_TRANSPORT
};

struct ngc_config_diagnostic {
    enum ngc_config_error code;
    size_t line; /* 1-based line; 0 for whole-document error */
};

/* Parse exactly length bytes; the input need not be NUL-terminated.
 * Output is replaced only upon complete successful validation.
 * No I/O, shell expansion, network access or production activation.
 * The diagnostic is optional and contains no untrusted text.
 */
bool ngc_config_parse(const char *text, size_t length, struct ngc_config *out,
                      struct ngc_config_diagnostic *diagnostic);
/* Pure transport syntax and identity validation; not backend/trust
 * availability or permission validation. */
bool ngc_config_transport_valid(const struct ngc_config *config);
const char *ngc_config_error_name(enum ngc_config_error code);

#endif
