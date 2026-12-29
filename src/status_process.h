/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef NGC_STATUS_PROCESS_H
#define NGC_STATUS_PROCESS_H

#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>

/* Inspect a live Linux process with the expected owner and this executable.
 * Start ticks distinguish process instances even when a PID is reused.
 * No signalling, process control, or change to caller output on failure. */
bool ngc_status_process(uint64_t pid, uid_t owner, gid_t group, uint64_t *start_ticks);

#endif
