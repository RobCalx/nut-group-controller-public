/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef NGC_LOG_H
#define NGC_LOG_H
#include "runtime.h"

/* Syslog/JOURNAL priority values. The sink is diagnostic only. */
enum ngc_priority {
    NGC_PRIO_ERROR = 3, NGC_PRIO_WARNING = 4, NGC_PRIO_NOTICE = 5,
    NGC_PRIO_INFO = 6, NGC_PRIO_DEBUG = 7
};
typedef void (*ngc_log_sink)(void *context, enum ngc_priority priority,
                            const char *message);
struct ngc_warning {
    bool active;
    uint64_t last_ms;
};
struct ngc_log {
    enum ngc_log_level level;
    uint64_t repeat_ms;
    ngc_log_sink sink;
    void *context;
    struct ngc_warning nut, power, charge;
    enum ngc_power last_power;
    bool reconciled;
    unsigned confirmed;
};

bool ngc_log_init(struct ngc_log *log, const struct ngc_config *config,
                  ngc_log_sink sink, void *context);
void ngc_log_message(struct ngc_log *log, enum ngc_priority priority,
                     const char *format, ...)
    __attribute__((format(printf, 3, 4)));
/* Only completed runtime observations. Caller provides monotonic time.
 * This module never affects group decisions or writes controller state. */
void ngc_log_observe(struct ngc_log *log, uint64_t now_ms,
                     const struct ngc_runtime_report *report,
                     const struct ngc_controller *controller);
const char *ngc_log_fault(enum ngc_controller_fault fault);
/* One bounded line, with systemd-compatible priority prefix. Context
 * points to a stable enum ngc_mode (NULL selects TEST). */
void ngc_log_stderr(void *context, enum ngc_priority priority, const char *message);
#endif
