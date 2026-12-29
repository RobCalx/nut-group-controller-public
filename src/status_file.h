/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef NGC_STATUS_FILE_H
#define NGC_STATUS_FILE_H

#include "status_record.h"

#define NGC_STATUS_FILE "status.snapshot"
#define NGC_STATUS_TEMP "status.snapshot.tmp"

enum ngc_status_file_result {
    NGC_STATUS_FILE_OK,
    NGC_STATUS_FILE_UNAVAILABLE,
    NGC_STATUS_FILE_INVALID,
    NGC_STATUS_FILE_MISMATCH,
    NGC_STATUS_FILE_STALE
};

/* Borrowed descriptor for an already provisioned trusted private runtime
 * directory (0700). The single writer is the controller's owner. No
 * durable state or publisher handles, locks, fsync or network queries.
 * Failures affect diagnostics only. A left-over temp is never opened. */
bool ngc_status_file_publish(int dir, const struct ngc_config *cfg,
                             const struct ngc_status_record *record);

/* Read a complete versioned snapshot, never follow a symlink or open
 * special-file data. Caller must establish process-instance liveness
 * before rendering. No changes to the status or controller files.
 * Invalid/unavailable output leaves the caller's record unchanged. */
enum ngc_status_file_result ngc_status_file_read(
    int dir, uid_t owner, gid_t group, const struct ngc_config *cfg,
    uint64_t now_ms, struct ngc_status_record *out);

#endif
